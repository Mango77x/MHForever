package io.github.mango77x.mhforever;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.RectF;

// Where the on-screen controls are, how big and how visible: the defaults below, with what the player moved or resized
// in the editor (TouchEditor) on top, kept in the app's preferences. Positions are fractions of the screen, so they hold
// on another screen.
final class TouchLayout {
    static final int STICK = 0, DPAD = 1, FACE = 2, L = 3, R = 4, SELECT = 5, START = 6, MENU = 7, COUNT = 8;

    private static final String[] NAMES = {"stick", "dpad", "face", "l", "r", "select", "start", "menu"};
    // Each control's middle. L and R are within reach of the thumbs and the index fingers alike, and leave the top
    // corners to the game's clock.
    private static final float[] DEFAULT_X = {0.135f, 0.105f, 0.885f, 0.055f, 0.945f, 0.43f, 0.57f, 0.965f};
    private static final float[] DEFAULT_Y = {0.80f, 0.49f, 0.60f, 0.29f, 0.29f, 0.965f, 0.965f, 0.075f};
    // Half of each control's width and height, in units (a unit is 8.5% of the screen's short side).
    private static final float[] HALF_W = {1.9f, 1.75f, 2.35f, 1.2f, 1.2f, 1.0f, 1.0f, 0.55f};
    private static final float[] HALF_H = {1.9f, 1.75f, 2.35f, 0.55f, 0.55f, 0.4f, 0.4f, 0.55f};

    static final float MIN_SIZE = 0.6f, MAX_SIZE = 1.8f, MIN_OPACITY = 0.1f;

    private final float[] fx = new float[COUNT], fy = new float[COUNT], size = new float[COUNT];
    private final RectF[] rects = new RectF[COUNT];
    private float opacity;
    private boolean vibrate;
    private int width, height;
    private float unit;
    private final SharedPreferences saved;

    TouchLayout(Context context) {
        saved = context.getSharedPreferences("touch", Context.MODE_PRIVATE);
        for (int i = 0; i < COUNT; ++i) {
            rects[i] = new RectF();
            fx[i] = saved.getFloat(NAMES[i] + ".x", DEFAULT_X[i]);
            fy[i] = saved.getFloat(NAMES[i] + ".y", DEFAULT_Y[i]);
            size[i] = clamp(saved.getFloat(NAMES[i] + ".size", 1f), MIN_SIZE, MAX_SIZE);
        }
        opacity = clamp(saved.getFloat("opacity", 0.55f), MIN_OPACITY, 1f);
        vibrate = saved.getBoolean("vibrate", true);
    }

    void save() {
        SharedPreferences.Editor e = saved.edit();
        for (int i = 0; i < COUNT; ++i) {
            e.putFloat(NAMES[i] + ".x", fx[i]).putFloat(NAMES[i] + ".y", fy[i]).putFloat(NAMES[i] + ".size", size[i]);
        }
        e.putFloat("opacity", opacity).putBoolean("vibrate", vibrate);
        e.commit(); // the game's process may end at any moment
    }

    void reset() {
        System.arraycopy(DEFAULT_X, 0, fx, 0, COUNT);
        System.arraycopy(DEFAULT_Y, 0, fy, 0, COUNT);
        java.util.Arrays.fill(size, 1f);
        opacity = 0.55f;
        vibrate = true;
        place();
    }

    void resize(int w, int h) {
        width = w;
        height = h;
        unit = Math.min(w, h) * 0.085f;
        place();
    }

    private void place() {
        for (int i = 0; i < COUNT; ++i) {
            float hw = HALF_W[i] * unit * size[i], hh = HALF_H[i] * unit * size[i];
            float x = clamp(fx[i] * width, hw, Math.max(hw, width - hw)), y = clamp(fy[i] * height, hh, Math.max(hh, height - hh));
            rects[i].set(x - hw, y - hh, x + hw, y + hh);
        }
    }

    RectF rect(int control) { return rects[control]; }
    float x(int control) { return rects[control].centerX(); }
    float y(int control) { return rects[control].centerY(); }
    // The control's radius (the stick's ring, the cross and the four buttons, the menu button).
    float radius(int control) { return rects[control].height() / 2; }
    float unit() { return unit; }
    float opacity() { return opacity; }
    boolean vibrate() { return vibrate; }
    float size(int control) { return size[control]; }

    void moveTo(int control, float x, float y) {
        if (width <= 0 || height <= 0) return;
        fx[control] = x / width;
        fy[control] = y / height;
        place();
        fx[control] = x(control) / width; // kept inside the screen
        fy[control] = y(control) / height;
    }

    void setSize(int control, float v) {
        size[control] = clamp(v, MIN_SIZE, MAX_SIZE);
        place();
    }

    void setOpacity(float v) { opacity = clamp(v, MIN_OPACITY, 1f); }
    void setVibrate(boolean v) { vibrate = v; }

    static float clamp(float v, float low, float high) { return Math.max(low, Math.min(high, v)); }
}
