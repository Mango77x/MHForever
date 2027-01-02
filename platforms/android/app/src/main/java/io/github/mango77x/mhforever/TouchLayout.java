package io.github.mango77x.mhforever;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.RectF;

import java.util.Arrays;

// The on-screen controls: which there are, where, how big, how visible and what a touch does. The defaults below, with what
// the player changed in the editor (TouchEditor) on top, kept in the app's preferences. Positions are fractions of the
// screen, so they hold on another screen.
//
// The D-pad and the action buttons are one control each until the player separates them into their four buttons, and the
// player's own buttons press any number of the game's at once. A button that does an action (Settings, Controls) is there
// while the action is possible; until the player moves it, it takes a free place around the action buttons and keeps it.
final class TouchLayout {
    static final int STICK = 0, DPAD = 1, FACE = 2, L = 3, R = 4, SELECT = 5, START = 6, MENU = 7;
    static final int L2 = 8, R2 = 9, L3 = 10, R3 = 11; // the ones a PlayStation 2 controller has and a PSP does not (L3 and R3: a 3DS game too; all: a Wii U game)
    static final int UP = 12, DOWN = 13, LEFT = 14, RIGHT = 15, TRIANGLE = 16, CIRCLE = 17, CROSS = 18, SQUARE = 19;
    static final int CUSTOM = 20, CUSTOMS = 8, ACTION = CUSTOM + CUSTOMS, ACTIONS = 32, COUNT = ACTION + ACTIONS;

    // What a touch on a single button does: hold it for as long as the finger stays, leave it held after a tap or a double
    // tap until the next tap, or press it again and again.
    static final int NORMAL = 0, TAP_LOCKS = 1, DOUBLE_TAP_LOCKS = 2, RAPID = 3, PRESSES = 4;

    private static final String[] NAMES = {"stick", "dpad", "face", "l", "r", "select", "start", "menu", "l2", "r2", "l3", "r3", "up", "down", "left", "right",
            "triangle", "circle", "cross", "square"};
    // Each control's middle. L and R are within reach of the thumbs and the index fingers alike, and leave the top
    // corners to the game's clock; L2 and R2 are next to them, L3 and R3 next to Select and Start. The separate buttons start where they were in their group (separate).
    private static final float[] DEFAULT_X = {0.135f, 0.105f, 0.885f, 0.055f, 0.945f, 0.43f, 0.57f, 0.965f, 0.175f, 0.825f, 0.31f, 0.69f};
    private static final float[] DEFAULT_Y = {0.80f, 0.49f, 0.60f, 0.29f, 0.29f, 0.965f, 0.965f, 0.075f, 0.29f, 0.29f, 0.965f, 0.965f};
    // Half of each control's width and height, in units (a unit is 8.5% of the screen's short side).
    private static final float[] HALF_W = {1.9f, 1.75f, 2.35f, 1.2f, 1.2f, 1.0f, 1.0f, 0.55f, 1.2f, 1.2f, 1.0f, 1.0f};
    private static final float[] HALF_H = {1.9f, 1.75f, 2.35f, 0.55f, 0.55f, 0.4f, 0.4f, 0.55f, 0.55f, 0.55f, 0.4f, 0.4f};
    private static final float HALF_CUSTOM = 0.85f;
    // A group's four buttons: how far from its middle and how big, as shares of its radius.
    static final float DPAD_REACH = 0.64f, DPAD_PART = 0.36f, FACE_REACH = 0.65f, FACE_PART = 0.35f;
    private static final int[] PART_DX = {0, 0, -1, 1, 0, 1, 0, -1}, PART_DY = {-1, 1, 0, 0, -1, 0, 1, 0}; // from UP on

    static final float MIN_SIZE = 0.6f, MAX_SIZE = 1.8f, MIN_OPACITY = 0.1f;

    private final float[] fx = new float[COUNT], fy = new float[COUNT], size = new float[COUNT];
    private final int[] press = new int[COUNT];
    private final int[] custom = new int[CUSTOMS]; // the gamepad buttons each one presses (a bit each); 0: there is none
    private String[] actions = {};                       // the names of the ones that do an action
    private final String[] labels = new String[ACTIONS]; // what each does now; null: nothing, it is not there
    private final boolean[] moved = new boolean[ACTIONS]; // the player chose its place
    private final int[] spot = new int[ACTIONS]; // the place it last took by itself (ring * 100 + step), or -1
    private final boolean[] placed = new boolean[ACTIONS];
    // The places around the action buttons: rings, by their radius in units, the first angle and the step to the next (degrees,
    // anticlockwise from the right).
    private static final float[][] RINGS = {{3.5f, 101, 30, 5}, {5.45f, 98, 20, 7}, {7.4f, 104, 15, 9}, {9.35f, 108, 12, 11}};
    private final RectF[] rects = new RectF[COUNT];
    private boolean dpadApart, faceApart;
    private float opacity;
    private boolean vibrate;
    private int width, height;
    private float unit;
    private final SharedPreferences saved;
    private final int console; // the game's (TouchArt)

    TouchLayout(Context context, int console) {
        this.console = console;
        saved = context.getSharedPreferences("touch", Context.MODE_PRIVATE);
        defaults();
        for (int i = 0; i < COUNT; ++i) {
            rects[i] = new RectF();
            if (i >= ACTION) continue; // setActions
            fx[i] = saved.getFloat(name(i) + ".x", fx[i]);
            fy[i] = saved.getFloat(name(i) + ".y", fy[i]);
            size[i] = clamp(saved.getFloat(name(i) + ".size", 1f), MIN_SIZE, MAX_SIZE);
            press[i] = Math.floorMod(saved.getInt(name(i) + ".press", NORMAL), PRESSES);
        }
        for (int i = 0; i < CUSTOMS; ++i) custom[i] = saved.getInt(name(CUSTOM + i) + ".buttons", 0);
        dpadApart = saved.getBoolean("dpad.apart", false);
        faceApart = saved.getBoolean("face.apart", false);
        opacity = clamp(saved.getFloat("opacity", opacity), MIN_OPACITY, 1f);
        vibrate = saved.getBoolean("vibrate", vibrate);
    }

    private String name(int control) {
        return control < CUSTOM ? NAMES[control] : control < ACTION ? "custom" + (control - CUSTOM) : "action." + actions[control - ACTION];
    }

    // The buttons that do an action, once the game has said which there are.
    void setActions(String[] names) {
        actions = names.length <= ACTIONS ? names : Arrays.copyOf(names, ACTIONS);
        Arrays.fill(labels, null);
        Arrays.fill(spot, -1);
        for (int i = 0; i < actions.length; ++i) {
            int control = ACTION + i;
            moved[i] = saved.contains(name(control) + ".x");
            fx[control] = saved.getFloat(name(control) + ".x", 0.5f);
            fy[control] = saved.getFloat(name(control) + ".y", 0.5f);
            size[control] = clamp(saved.getFloat(name(control) + ".size", 1f), MIN_SIZE, MAX_SIZE);
            press[control] = Math.floorMod(saved.getInt(name(control) + ".press", NORMAL), PRESSES);
        }
        place();
    }
    int actionCount() { return actions.length; }
    String label(int control) { return labels[control - ACTION]; }

    // What they do now. Whether anything changed.
    boolean setLabels(String[] now) {
        boolean changed = false;
        for (int i = 0; i < actions.length; ++i) {
            String label = i < now.length && !now[i].isEmpty() ? now[i] : null;
            if (label == null ? labels[i] == null : label.equals(labels[i])) continue;
            labels[i] = label;
            changed = true;
        }
        if (changed) place();
        return changed;
    }

    // The ones the player has not moved: each where it was the last time, if nothing took that place, and the others in order
    // in the first one that is free. So a button does not jump when the ones around it come and go.
    private void placeActions() {
        for (int i = 0; i < actions.length; ++i) placed[i] = moved[i];
        for (int i = 0; i < actions.length; ++i) {
            if (!placed[i] && labels[i] != null && spot[i] >= 0) placed[i] = take(i, spot[i] / 100, spot[i] % 100);
        }
        for (int i = 0; i < actions.length; ++i) {
            if (placed[i] || labels[i] == null) continue;
            for (int ring = 0; ring < RINGS.length && !placed[i]; ++ring) {
                for (int k = 0; k < RINGS[ring][3] && !placed[i]; ++k) placed[i] = take(i, ring, k);
            }
        }
    }

    // Puts it there if it fits on the screen and touches no other; when no place does, it stays in the last one tried.
    private boolean take(int action, int ring, int k) {
        double angle = Math.toRadians(RINGS[ring][1] + RINGS[ring][2] * k);
        float x = x(FACE) + (float) Math.cos(angle) * RINGS[ring][0] * unit, y = y(FACE) - (float) Math.sin(angle) * RINGS[ring][0] * unit;
        float r = HALF_CUSTOM * unit * size[ACTION + action];
        rects[ACTION + action].set(x - r, y - r, x + r, y + r);
        if (x <= width * 0.4f || y <= r || y >= height - r) return false;
        if (console == TouchArt.WIIU && x + r > width * 0.67f && y - r < height * 0.285f) return false; // the GamePad's screen
        for (int i = L; i < COUNT; ++i) {
            if (!shown(i) || (i >= ACTION && (i == ACTION + action || !placed[i - ACTION]))) continue;
            RectF o = rects[i];
            if (x + r > o.left && x - r < o.right && y + r > o.top && y - r < o.bottom) return false;
        }
        spot[action] = ring * 100 + k;
        return true;
    }

    void save() {
        SharedPreferences.Editor e = saved.edit();
        for (int i = 0; i < ACTION + actions.length; ++i) {
            if (i < ACTION || moved[i - ACTION]) e.putFloat(name(i) + ".x", fx[i]).putFloat(name(i) + ".y", fy[i]);
            else e.remove(name(i) + ".x").remove(name(i) + ".y");
            e.putFloat(name(i) + ".size", size[i]).putInt(name(i) + ".press", press[i]);
        }
        for (int i = 0; i < CUSTOMS; ++i) e.putInt(name(CUSTOM + i) + ".buttons", custom[i]);
        e.putBoolean("dpad.apart", dpadApart).putBoolean("face.apart", faceApart);
        e.putFloat("opacity", opacity).putBoolean("vibrate", vibrate);
        e.commit(); // the game's process may end at any moment
    }

    private void defaults() {
        Arrays.fill(fx, 0.5f);
        Arrays.fill(fy, 0.5f);
        System.arraycopy(DEFAULT_X, 0, fx, 0, DEFAULT_X.length);
        System.arraycopy(DEFAULT_Y, 0, fy, 0, DEFAULT_Y.length);
        if (console == TouchArt.N3DS) { // the four at the bottom keep clear of the game's items, on their right
            fx[L3] = 0.29f;
            fx[SELECT] = 0.39f;
            fx[START] = 0.49f;
            fx[R3] = 0.59f;
        }
        if (console == TouchArt.WIIU) fy[R] = fy[R2] = 0.335f; // the GamePad's screen is above them
        Arrays.fill(size, 1f);
        Arrays.fill(press, NORMAL);
        Arrays.fill(custom, 0);
        Arrays.fill(moved, false);
        dpadApart = faceApart = false;
        opacity = 0.55f;
        vibrate = true;
    }

    void reset() {
        defaults();
        place();
    }

    void resize(int w, int h) {
        width = w;
        height = h;
        unit = Math.min(w, h) * 0.085f;
        place();
    }

    private static float halfWidth(int i) {
        return i < UP ? HALF_W[i] : i < TRIANGLE ? HALF_W[DPAD] * DPAD_PART : i < CUSTOM ? HALF_W[FACE] * FACE_PART : HALF_CUSTOM;
    }

    private static float halfHeight(int i) { return i < UP ? HALF_H[i] : halfWidth(i); }

    private void place() {
        for (int i = 0; i < COUNT; ++i) {
            float hw = halfWidth(i) * unit * size[i], hh = halfHeight(i) * unit * size[i];
            float x = clamp(fx[i] * width, hw, Math.max(hw, width - hw)), y = clamp(fy[i] * height, hh, Math.max(hh, height - hh));
            rects[i].set(x - hw, y - hh, x + hw, y + hh);
        }
        if (width > 0) placeActions();
    }

    // Whether the control is on the screen: a group or its separate buttons, and the player's own buttons that exist.
    boolean shown(int control) {
        if (control == DPAD) return !dpadApart;
        if (control == FACE) return !faceApart;
        if (control >= ACTION) return control < ACTION + actions.length && labels[control - ACTION] != null;
        if (control >= CUSTOM) return custom[control - CUSTOM] != 0;
        if (control >= TRIANGLE) return faceApart;
        if (control >= L2 && control <= R3) return console == TouchArt.PS2 || console == TouchArt.WIIU || (console == TouchArt.N3DS && control >= L3);
        return control < UP || dpadApart;
    }

    // Whether it presses the same game buttons wherever it is touched: those have a way to press (press()).
    static boolean single(int control) { return control >= L2 || (control >= L && control <= START); }
    // The group a separate button comes from, or -1.
    static int groupOf(int control) { return control < UP || control >= CUSTOM ? -1 : control < TRIANGLE ? DPAD : FACE; }

    // A group's four buttons become a control each, where they are now, or go back to being the group.
    void separate(int group, boolean apart) {
        if (group == DPAD) dpadApart = apart;
        else faceApart = apart;
        int first = group == DPAD ? UP : TRIANGLE;
        float reach = radius(group) * (group == DPAD ? DPAD_REACH : FACE_REACH);
        for (int i = first; i < first + 4; ++i) {
            press[i] = NORMAL;
            if (!apart) continue;
            size[i] = size[group];
            moveTo(i, x(group) + PART_DX[i - UP] * reach, y(group) + PART_DY[i - UP] * reach);
        }
    }

    // A place for a new button of the player's, or -1 when they are all taken. It exists once it presses something.
    int freeCustom() {
        for (int i = 0; i < CUSTOMS; ++i) {
            if (custom[i] != 0) continue;
            int control = CUSTOM + i;
            size[control] = 1f;
            press[control] = NORMAL;
            fx[control] = 0.73f + 0.065f * (i % 3); // beside the editor's panel
            fy[control] = 0.13f + 0.17f * (i / 3);
            place();
            return control;
        }
        return -1;
    }

    // The gamepad buttons of one of the player's own.
    int customButtons(int control) { return custom[control - CUSTOM]; }
    void setCustomButtons(int control, int buttons) { custom[control - CUSTOM] = buttons; }

    int press(int control) { return press[control]; }
    void setPress(int control, int v) { press[control] = Math.floorMod(v, PRESSES); }

    RectF rect(int control) { return rects[control]; }
    float x(int control) { return rects[control].centerX(); }
    float y(int control) { return rects[control].centerY(); }
    // The control's radius (the stick's ring, the cross and the four buttons, the round ones).
    float radius(int control) { return rects[control].height() / 2; }
    float unit() { return unit; }
    float opacity() { return opacity; }
    boolean vibrate() { return vibrate; }
    float size(int control) { return size[control]; }

    void moveTo(int control, float x, float y) {
        if (width <= 0 || height <= 0) return;
        if (control >= ACTION) moved[control - ACTION] = true;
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
