package io.github.mango77x.mhforever;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;

// The signs of the game's buttons, drawn (a font may lack them), for the controls and their editor.
final class TouchArt {
    // SDL_GamepadButton numbers.
    static final int SOUTH = 0, EAST = 1, WEST = 2, NORTH = 3, BACK = 4, GUIDE = 5, START = 6;
    static final int L = 9, R = 10, UP = 11, DOWN = 12, LEFT = 13, RIGHT = 14;
    static final int L3 = 7, R3 = 8;
    static final int L2 = 18, R2 = 19; // the triggers, which are axes for SDL (platforms/android/touch_pad.cpp)
    private static final int[] PSP_CHOICES = {NORTH, EAST, SOUTH, WEST, UP, DOWN, LEFT, RIGHT, L, R, BACK, START};
    private static final int[] PS2_CHOICES = {NORTH, EAST, SOUTH, WEST, UP, DOWN, LEFT, RIGHT, L, R, L2, R2, BACK, START, L3, R3};
    private static final int[] N3DS_CHOICES = {NORTH, EAST, SOUTH, WEST, UP, DOWN, LEFT, RIGHT, L, R, BACK, START, L3, R3};
    static final int MOST_CHOICES = PS2_CHOICES.length;
    // The ones a button of the player's can press, in the order they are shown.
    static int[] choices = PSP_CHOICES;
    // The console whose buttons they are (nativeConsole): the PlayStation 2's controller has more than a PSP, and the 3DS's are
    // letters. Its games' kick and target camera, which that console has on its touch screen, are L3 and R3 here. The Wii U's
    // GamePad has the PlayStation 2's buttons under other names.
    static final int PSP = 0, PS2 = 1, N3DS = 2, WIIU = 3;
    private static boolean ps2, n3ds, wiiu, letters;
    static void setConsole(int console) {
        ps2 = console == PS2;
        n3ds = console == N3DS;
        wiiu = console == WIIU;
        letters = n3ds || wiiu;
        choices = ps2 || wiiu ? PS2_CHOICES : n3ds ? N3DS_CHOICES : PSP_CHOICES;
    }
    static String left() { return ps2 ? "L1" : "L"; }
    static String right() { return ps2 ? "R1" : "R"; }
    static String select() { return wiiu ? "−" : "SELECT"; }
    static String start() { return wiiu ? "+" : "START"; }
    static String leftTrigger() { return wiiu ? "ZL" : "L2"; }
    static String rightTrigger() { return wiiu ? "ZR" : "R2"; }
    static String leftStick() { return n3ds ? "KICK" : "L3"; }
    // What the editor calls a control: `name`, unless this console has it as something else.
    static String name(int control, String name) {
        if (!letters) return name;
        switch (control) {
            case TouchLayout.L3: return n3ds ? "Kick" : name;
            case TouchLayout.R3: return n3ds ? "Target camera" : name;
            case TouchLayout.SELECT: return wiiu ? "−" : name;
            case TouchLayout.START: return wiiu ? "+" : name;
            case TouchLayout.L2: return leftTrigger();
            case TouchLayout.R2: return rightTrigger();
            case TouchLayout.TRIANGLE: return "X";
            case TouchLayout.CIRCLE: return "A";
            case TouchLayout.CROSS: return "B";
            case TouchLayout.SQUARE: return "Y";
            default: return name;
        }
    }
    static String rightStick() { return n3ds ? "TARGET" : "R3"; }

    private static final Path path = new Path();

    private TouchArt() {}

    // The sign of a gamepad button around (x, y), within r: lines with `line`, text and arrows with `text`.
    static void sign(Canvas c, int button, float x, float y, float r, Paint line, Paint text) {
        if (letters && button <= NORTH) { // by position, as on the console
            label(c, button == NORTH ? "X" : button == EAST ? "A" : button == SOUTH ? "B" : "Y", x, y, r * 2.3f, text);
            return;
        }
        switch (button) {
            case NORTH:
                path.reset();
                path.moveTo(x, y - r);
                path.lineTo(x + r * 0.95f, y + r * 0.7f);
                path.lineTo(x - r * 0.95f, y + r * 0.7f);
                path.close();
                c.drawPath(path, line);
                break;
            case EAST: c.drawCircle(x, y, r * 0.9f, line); break;
            case SOUTH:
                c.drawLine(x - r * 0.75f, y - r * 0.75f, x + r * 0.75f, y + r * 0.75f, line);
                c.drawLine(x - r * 0.75f, y + r * 0.75f, x + r * 0.75f, y - r * 0.75f, line);
                break;
            case WEST: c.drawRect(x - r * 0.8f, y - r * 0.8f, x + r * 0.8f, y + r * 0.8f, line); break;
            case UP: arrow(c, x, y, 0, -1, r, text); break;
            case DOWN: arrow(c, x, y, 0, 1, r, text); break;
            case LEFT: arrow(c, x, y, -1, 0, r, text); break;
            case RIGHT: arrow(c, x, y, 1, 0, r, text); break;
            case L: label(c, left(), x, y, r * (ps2 ? 1.5f : 1.9f), text); break;
            case R: label(c, right(), x, y, r * (ps2 ? 1.5f : 1.9f), text); break;
            case L2: label(c, leftTrigger(), x, y, r * 1.5f, text); break;
            case R2: label(c, rightTrigger(), x, y, r * 1.5f, text); break;
            case L3: label(c, n3ds ? "KCK" : "L3", x, y, r * (n3ds ? 1.1f : 1.5f), text); break;
            case R3: label(c, n3ds ? "TGT" : "R3", x, y, r * (n3ds ? 1.1f : 1.5f), text); break;
            case BACK: label(c, wiiu ? "−" : "SEL", x, y, r * 1.1f, text); break;
            case START: label(c, wiiu ? "+" : "STA", x, y, r * 1.1f, text); break;
            default: break;
        }
    }

    private static void arrow(Canvas c, float x, float y, float dx, float dy, float s, Paint fill) {
        path.reset();
        path.moveTo(x + dx * s, y + dy * s);
        path.lineTo(x - dx * s * 0.7f + dy * s, y - dy * s * 0.7f + dx * s);
        path.lineTo(x - dx * s * 0.7f - dy * s, y - dy * s * 0.7f - dx * s);
        path.close();
        c.drawPath(path, fill);
    }

    // Every button of `buttons` (a bit each) inside a circle of radius r: one large, two side by side, up to four in two rows.
    static void signs(Canvas c, int buttons, float x, float y, float r, Paint line, Paint text) {
        int count = Integer.bitCount(buttons);
        if (count > 4) { // too many to tell apart
            label(c, count + "×", x, y, r * 0.8f, text);
            return;
        }
        float s = count <= 1 ? r * 0.42f : count == 2 ? r * 0.29f : r * 0.24f, gap = count == 2 ? r * 0.4f : r * 0.34f;
        int at = 0;
        for (int b : choices) {
            if ((buttons & (1 << b)) == 0) continue;
            float sx = count <= 1 || (count == 3 && at == 2) ? x : x + (at % 2 == 0 ? -gap : gap);
            float sy = count <= 2 ? y : y + (at < 2 ? -gap : gap);
            sign(c, b, sx, sy, s, line, text);
            ++at;
        }
    }

    // What a button does, in as many lines as fit a circle of radius r. A name's explanation, after a comma, is left out.
    static void words(Canvas c, String s, float x, float y, float r, Paint text) {
        int comma = s.indexOf(',');
        String[] words = (comma > 0 ? s.substring(0, comma) : s).split(" ");
        float size = r * 0.36f;
        text.setTextSize(size);
        java.util.ArrayList<String> lines = new java.util.ArrayList<>();
        float widest = 0;
        for (String word : words) {
            int last = lines.size() - 1;
            String longer = last >= 0 ? lines.get(last) + " " + word : word;
            if (last >= 0 && text.measureText(longer) <= r * 1.7f) lines.set(last, longer);
            else lines.add(word);
        }
        for (String one : lines) widest = Math.max(widest, text.measureText(one));
        size *= Math.min(1f, Math.min(r * 1.8f / Math.max(1f, widest), 4f / lines.size()));
        for (int i = 0; i < lines.size(); ++i) label(c, lines.get(i), x, y + (i - (lines.size() - 1) / 2f) * size * 1.08f, size, text);
    }

    static void label(Canvas c, String s, float x, float y, float size, Paint text) {
        text.setTextSize(size);
        c.drawText(s, x, y - (text.descent() + text.ascent()) / 2, text);
    }
}
