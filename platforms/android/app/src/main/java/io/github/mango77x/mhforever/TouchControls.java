package io.github.mango77x.mhforever;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

// On-screen controls for playing without a controller, drawn over the game. They reach the game as one more SDL
// gamepad (platforms/android/touch_pad.cpp), so the bindings and the menu treat them like a real one.
//
// Left: the D-pad (the camera, as on the PSP) and the analog stick (moving). Right: the face buttons; a drag anywhere
// else on the right half turns the camera too. L and R in the top corners, Select and Start at the bottom, and the
// in-game menu at the top. They hide as soon as a real controller is used and come back at the next touch, and step
// aside while the in-game menu is open (it takes touches itself).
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

    private static final class Finger {
        int kind;
        int button;           // BUTTON: the button under it (face buttons follow the finger)
        float startX, startY; // CAMERA: where the drag started
        float x, y;
    }

    private final SparseArray<Finger> fingers = new SparseArray<>();
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private boolean shown;
    private int paddles; // the handheld's back buttons held (setPaddle)
    private boolean menu;
    private int sentButtons = -1;
    // A press reaches the game only when SDL next reads the pad: a quick tap is held this long so it is never lost.
    private static final long MIN_PRESS_MS = 60;
    private final long[] pressedUntil = new long[32];
    private int rawButtons;
    private final Runnable resend = this::send;
    private float sentLx, sentLy, sentRx, sentRy;

    // Layout, from the view's size (onSizeChanged).
    private float u;                   // one unit: the size everything is drawn at
    private float dpadX, dpadY, dpadR;
    private float stickX, stickY, stickR;
    private float faceX, faceY, faceOffset, faceR;
    private final RectF lRect = new RectF(), rRect = new RectF(), selectRect = new RectF(), startRect = new RectF();
    private float menuX, menuY, menuR;

    public TouchControls(Context context) {
        super(context);
        line.setStyle(Paint.Style.STROKE);
        line.setColor(Color.argb(150, 255, 255, 255));
        fill.setStyle(Paint.Style.FILL);
        text.setColor(Color.argb(190, 255, 255, 255));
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
        if (!shown) return;
        shown = false;
        release();
        invalidate();
    }

    // The in-game menu opens and closes on its own (its buttons, Back): follow it.
    private final Runnable menuWatch = new Runnable() {
        @Override
        public void run() {
            nativeAttach(); // the pad is there before the first press, which would be lost otherwise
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
        u = Math.min(w, h) * 0.085f;
        dpadX = w * 0.11f;
        dpadY = h * 0.42f;
        dpadR = u * 2.3f;
        stickX = w * 0.22f;
        stickY = h * 0.76f;
        stickR = u * 2.0f;
        faceX = w * 0.87f;
        faceY = h * 0.60f;
        faceOffset = u * 1.7f;
        faceR = u * 0.95f;
        lRect.set(0, 0, w * 0.17f, u * 1.4f);
        rRect.set(w - w * 0.17f, 0, w, u * 1.4f);
        selectRect.set(w * 0.40f - u * 1.3f, h - u * 1.3f, w * 0.40f + u * 1.3f, h - u * 0.3f);
        startRect.set(w * 0.60f - u * 1.3f, h - u * 1.3f, w * 0.60f + u * 1.3f, h - u * 0.3f);
        menuX = w * 0.5f;
        menuY = u * 0.9f;
        menuR = u * 0.7f;
        line.setStrokeWidth(u * 0.08f);
        text.setTextSize(u * 0.8f);
    }

    // The face button under a point, or -1.
    private int faceAt(float x, float y) {
        float dx = x - faceX, dy = y - faceY;
        if (dx * dx + dy * dy > (faceOffset + faceR * 1.3f) * (faceOffset + faceR * 1.3f)) return -1;
        if (Math.abs(dx) > Math.abs(dy)) return dx > 0 ? EAST : WEST;
        return dy > 0 ? SOUTH : NORTH;
    }

    private static boolean near(float x, float y, float cx, float cy, float r) {
        float dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= r * r;
    }

    // What a new finger at (x, y) takes.
    private void grab(Finger f, float x, float y) {
        f.kind = NONE;
        f.startX = f.x = x;
        f.startY = f.y = y;
        int face = faceAt(x, y);
        if (face >= 0) { f.kind = BUTTON; f.button = face; }
        else if (lRect.contains(x, y)) { f.kind = BUTTON; f.button = L; }
        else if (rRect.contains(x, y)) { f.kind = BUTTON; f.button = R; }
        else if (selectRect.contains(x, y)) { f.kind = BUTTON; f.button = BACK; }
        else if (startRect.contains(x, y)) { f.kind = BUTTON; f.button = START; }
        else if (near(x, y, menuX, menuY, menuR * 1.5f)) { f.kind = BUTTON; f.button = GUIDE; }
        else if (near(x, y, dpadX, dpadY, dpadR * 1.2f)) f.kind = DPAD;
        else if (near(x, y, stickX, stickY, stickR * 1.6f)) f.kind = STICK;
        else if (x > getWidth() * 0.5f) f.kind = CAMERA;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (menu) return false; // the menu takes touches as the mouse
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
                fingers.put(e.getPointerId(index), f);
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); ++i) {
                    Finger f = fingers.get(e.getPointerId(i));
                    if (f == null) continue;
                    f.x = e.getX(i);
                    f.y = e.getY(i);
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
                case STICK:
                    lx = clamp((f.x - stickX) / stickR);
                    ly = clamp((f.y - stickY) / stickR);
                    break;
                case DPAD: {
                    float dx = f.x - dpadX, dy = f.y - dpadY;
                    float dead = dpadR * 0.25f;
                    // Eight ways: a direction counts when it is at least half the other one.
                    if (Math.abs(dx) > dead && Math.abs(dx) >= Math.abs(dy) * 0.5f) buttons |= 1 << (dx > 0 ? RIGHT : LEFT);
                    if (Math.abs(dy) > dead && Math.abs(dy) >= Math.abs(dx) * 0.5f) buttons |= 1 << (dy > 0 ? DOWN : UP);
                    break;
                }
                case CAMERA:
                    rx = clamp((f.x - f.startX) / (u * 1.5f));
                    ry = clamp((f.y - f.startY) / (u * 1.5f));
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

    private void circle(Canvas c, float x, float y, float r, boolean down) {
        fill.setColor(down ? Color.argb(110, 255, 255, 255) : Color.argb(45, 0, 0, 0));
        c.drawCircle(x, y, r, fill);
        c.drawCircle(x, y, r, line);
    }

    private void label(Canvas c, String s, float x, float y) {
        c.drawText(s, x, y - (text.descent() + text.ascent()) / 2, text);
    }

    private void pill(Canvas c, RectF r, String s, boolean down) {
        fill.setColor(down ? Color.argb(110, 255, 255, 255) : Color.argb(45, 0, 0, 0));
        float radius = r.height() / 2;
        c.drawRoundRect(r, radius, radius, fill);
        c.drawRoundRect(r, radius, radius, line);
        float size = text.getTextSize();
        text.setTextSize(r.height() * 0.5f);
        label(c, s, r.centerX(), r.centerY());
        text.setTextSize(size);
    }

    @Override
    protected void onDraw(Canvas c) {
        if (!shown || menu) return;
        // D-pad
        float a = dpadR * 0.62f, b = dpadR * 0.36f;
        circle(c, dpadX, dpadY - a, b, held(UP));
        circle(c, dpadX, dpadY + a, b, held(DOWN));
        circle(c, dpadX - a, dpadY, b, held(LEFT));
        circle(c, dpadX + a, dpadY, b, held(RIGHT));
        label(c, "▲", dpadX, dpadY - a);
        label(c, "▼", dpadX, dpadY + a);
        label(c, "◀", dpadX - a, dpadY);
        label(c, "▶", dpadX + a, dpadY);
        // Stick: the base and the knob
        circle(c, stickX, stickY, stickR, false);
        circle(c, stickX + sentLx * stickR * 0.6f, stickY + sentLy * stickR * 0.6f, stickR * 0.45f, sentLx != 0 || sentLy != 0);
        // Face buttons
        circle(c, faceX, faceY - faceOffset, faceR, held(NORTH));
        circle(c, faceX + faceOffset, faceY, faceR, held(EAST));
        circle(c, faceX, faceY + faceOffset, faceR, held(SOUTH));
        circle(c, faceX - faceOffset, faceY, faceR, held(WEST));
        label(c, "△", faceX, faceY - faceOffset);
        label(c, "○", faceX + faceOffset, faceY);
        label(c, "×", faceX, faceY + faceOffset);
        label(c, "□", faceX - faceOffset, faceY);
        // Shoulders, Select, Start, menu
        pill(c, lRect, "L", held(L));
        pill(c, rRect, "R", held(R));
        pill(c, selectRect, "SELECT", held(BACK));
        pill(c, startRect, "START", held(START));
        circle(c, menuX, menuY, menuR, held(GUIDE));
        label(c, "≡", menuX, menuY);
    }
}
