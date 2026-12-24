package io.github.mango77x.mhforever;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;

// Changing the on-screen controls, over the game (the game's menu opens it): drag a control to move it, tap it to choose it,
// and the panel changes its size, what a touch on it does, whether the D-pad and the action buttons are one control or
// four, and the player's own buttons. The panel moves as well: there may be something under it.
final class TouchEditor {
    private static final int SMALLER = 0, BIGGER = 1, FAINTER = 2, STRONGER = 3, PRESS = 4, GROUP = 5, CHOOSE = 6, REMOVE = 7, ADD = 8,
            VIBRATE = 9, RESET = 10, DONE = 11, BACK = 12, SIGN = 13, BUTTONS = SIGN + TouchArt.MOST_CHOICES;
    private static final String[] NAMES = {"Stick", "D-pad", "Action buttons", "", "", "Select", "Start", "Menu", "L2", "R2", "L3", "R3", "Up", "Down", "Left",
            "Right", "Triangle", "Circle", "Cross", "Square"};
    private static final String[] PRESSES = {"Normal", "Tap to lock", "Double-tap to lock", "Rapid"};
    private static final String[] HINTS = {"Held while you touch it.", "A tap keeps it held until the next one.",
            "Two taps keep it held until the next one.", "Pressed again and again while you touch it."};

    private final TouchLayout layout;
    private final Runnable done;
    private final RectF[] buttons = new RectF[BUTTONS]; // empty: not on the panel now
    private final RectF bar = new RectF();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private int selected = TouchLayout.STICK;
    private boolean choosing; // the panel shows the buttons one of the player's own presses
    private float sizeRow, opacityRow, pressRow;
    private static final int NOTHING = -1, PANEL = -2;
    private int dragging = NOTHING;
    private float gripX, gripY;
    private float panelX = -1, panelY = -1; // the panel's top left corner, once placed
    private int width, height;

    TouchEditor(TouchLayout layout, Runnable done) {
        this.layout = layout;
        this.done = done;
        for (int i = 0; i < BUTTONS; ++i) buttons[i] = new RectF();
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
    }

    private boolean custom() { return selected >= TouchLayout.CUSTOM && selected < TouchLayout.ACTION; }
    private boolean action() { return selected >= TouchLayout.ACTION; }

    private void place() {
        float u = layout.unit(), gap = u * 0.2f, row = u * 1.0f, step = row + gap, barW = u * 8.6f;
        for (RectF b : buttons) b.setEmpty();
        boolean single = TouchLayout.single(selected), part = TouchLayout.groupOf(selected) >= 0;
        boolean group = selected == TouchLayout.DPAD || selected == TouchLayout.FACE;
        int signs = (TouchArt.choices.length + 3) / 4, rows = choosing ? signs + 1 : 4 + (single ? 1 : 0) + (part || group || custom() ? 1 : 0);
        float barH = u * 1.5f + step * rows;
        if (panelX < 0) {
            panelX = (width - barW) / 2;
            panelY = (height - u * 1.5f - step * 6) / 2; // the most it can be, so that it grows downwards and stays on screen
        }
        panelX = TouchLayout.clamp(panelX, 0, Math.max(0, width - barW));
        panelY = TouchLayout.clamp(panelY, 0, Math.max(0, height - barH));
        bar.set(panelX, panelY, panelX + barW, panelY + barH);
        float left = bar.left + gap * 1.5f, right = bar.right - gap * 1.5f, half = (right - left - gap) / 2, y = bar.top + u * 1.35f;
        if (choosing) {
            float cell = (right - left - gap * 3) / 4;
            for (int i = 0; i < TouchArt.choices.length; ++i) {
                float x = left + (cell + gap) * (i % 4), top = y + step * (i / 4);
                buttons[SIGN + i].set(x, top, x + cell, top + row);
            }
            y += step * signs;
            buttons[BACK].set(left + half + gap, y, right, y + row);
            return;
        }
        float cell = u * 1.15f;
        sizeRow = y;
        buttons[SMALLER].set(right - cell * 2 - gap, y, right - cell - gap, y + row);
        buttons[BIGGER].set(right - cell, y, right, y + row);
        y += step;
        opacityRow = y;
        buttons[FAINTER].set(right - cell * 2 - gap, y, right - cell - gap, y + row);
        buttons[STRONGER].set(right - cell, y, right, y + row);
        y += step;
        if (single) {
            pressRow = y;
            buttons[PRESS].set(left + half + gap - u * 0.6f, y, right, y + row);
            y += step;
        }
        if (custom()) {
            buttons[CHOOSE].set(left, y, left + half, y + row);
            buttons[REMOVE].set(left + half + gap, y, right, y + row);
            y += step;
        } else if (part || group) {
            buttons[GROUP].set(left, y, right, y + row);
            y += step;
        }
        buttons[ADD].set(left, y, left + half, y + row);
        buttons[VIBRATE].set(left + half + gap, y, right, y + row);
        y += step;
        buttons[RESET].set(left, y, left + half, y + row);
        buttons[DONE].set(left + half + gap, y, right, y + row);
    }

    void touch(MotionEvent e) {
        float x = e.getX(), y = e.getY();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                dragging = NOTHING;
                for (int i = 0; i < BUTTONS; ++i) {
                    if (buttons[i].contains(x, y)) {
                        press(i);
                        return;
                    }
                }
                if (bar.contains(x, y)) {
                    dragging = PANEL;
                    gripX = x - bar.left;
                    gripY = y - bar.top;
                    return;
                }
                for (int i = 0; i < TouchLayout.COUNT; ++i) {
                    if (layout.shown(i) && layout.rect(i).contains(x, y)) dragging = i; // the last one is drawn on top
                }
                if (dragging < 0) return;
                if (dragging != selected) leaveChoosing();
                selected = dragging;
                gripX = x - layout.x(dragging);
                gripY = y - layout.y(dragging);
                break;
            case MotionEvent.ACTION_MOVE:
                if (dragging >= 0) layout.moveTo(dragging, x - gripX, y - gripY);
                else if (dragging == PANEL) {
                    panelX = Math.max(0, x - gripX);
                    panelY = Math.max(0, y - gripY);
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                dragging = NOTHING;
                break;
            default:
                break;
        }
    }

    // A button of the player's that presses nothing is not there any more.
    private void leaveChoosing() {
        choosing = false;
        if (custom() && layout.customButtons(selected) == 0) selected = TouchLayout.STICK;
    }

    private void press(int button) {
        switch (button) {
            case SMALLER: layout.setSize(selected, layout.size(selected) - 0.1f); break;
            case BIGGER: layout.setSize(selected, layout.size(selected) + 0.1f); break;
            case FAINTER: layout.setOpacity(layout.opacity() - 0.1f); break;
            case STRONGER: layout.setOpacity(layout.opacity() + 0.1f); break;
            case PRESS: layout.setPress(selected, layout.press(selected) + 1); break;
            case GROUP: {
                int group = TouchLayout.groupOf(selected);
                if (group >= 0) {
                    layout.separate(group, false);
                    selected = group;
                } else {
                    group = selected;
                    layout.separate(group, true);
                    selected = group == TouchLayout.DPAD ? TouchLayout.UP : TouchLayout.TRIANGLE;
                }
                break;
            }
            case CHOOSE: choosing = true; break;
            case REMOVE:
                layout.setCustomButtons(selected, 0);
                selected = TouchLayout.STICK;
                break;
            case ADD: {
                int free = layout.freeCustom();
                if (free < 0) break;
                selected = free;
                choosing = true;
                break;
            }
            case VIBRATE: layout.setVibrate(!layout.vibrate()); break;
            case RESET:
                layout.reset();
                selected = TouchLayout.STICK;
                break;
            case DONE: done.run(); break;
            case BACK: leaveChoosing(); break;
            default:
                if (button >= SIGN) layout.setCustomButtons(selected, layout.customButtons(selected) ^ (1 << TouchArt.choices[button - SIGN]));
                break;
        }
    }

    private String name() { return action() ? layout.label(selected) : custom() ? "Button " + (selected - TouchLayout.CUSTOM + 1) : selected == TouchLayout.L ? TouchArt.left()
            : selected == TouchLayout.R ? TouchArt.right() : TouchArt.name(selected, NAMES[selected]); }

    void draw(Canvas c) {
        float u = layout.unit();
        width = c.getWidth();
        height = c.getHeight();
        if (!layout.shown(selected) && !custom()) selected = TouchLayout.STICK; // its action is over
        place();
        line.setStrokeWidth(u * 0.04f);
        line.setPathEffect(new DashPathEffect(new float[] {u * 0.2f, u * 0.14f}, 0));
        for (int i = 0; i < TouchLayout.COUNT; ++i) {
            if (!layout.shown(i)) continue;
            line.setColor(i == selected ? 0xFFF4A63F : Color.argb(150, 255, 255, 255));
            c.drawRoundRect(layout.rect(i), u * 0.2f, u * 0.2f, line);
        }
        line.setPathEffect(null);
        fill.setColor(0xF017131A);
        c.drawRoundRect(bar, u * 0.35f, u * 0.35f, fill);
        label(c, choosing ? "Buttons it presses" : name(), bar.centerX(), bar.top + u * 0.46f, u * 0.46f, 0xFFF3EEE8, Paint.Align.CENTER);
        label(c, choosing ? "Choose one or more." : TouchLayout.single(selected) ? HINTS[layout.press(selected)] : "Drag a control to move it.",
                bar.centerX(), bar.top + u * 0.98f, u * 0.33f, 0xFFB5AFB8, Paint.Align.CENTER);
        if (choosing) {
            line.setStrokeWidth(u * 0.05f);
            for (int i = 0; i < TouchArt.choices.length; ++i) {
                RectF b = buttons[SIGN + i];
                boolean on = (layout.customButtons(selected) & (1 << TouchArt.choices[i])) != 0;
                fill.setColor(on ? 0xFFF4A63F : 0xFF2E2931);
                c.drawRoundRect(b, u * 0.22f, u * 0.22f, fill);
                int color = on ? 0xFF17131A : 0xFFF3EEE8;
                line.setColor(color);
                text.setColor(color);
                text.setTextAlign(Paint.Align.CENTER);
                TouchArt.sign(c, TouchArt.choices[i], b.centerX(), b.centerY(), u * 0.27f, line, text);
            }
            button(c, BACK, "Back", true);
            return;
        }
        row(c, "Size", Math.round(layout.size(selected) * 100) + "%", sizeRow, buttons[SMALLER]);
        row(c, "Opacity (all)", Math.round(layout.opacity() * 100) + "%", opacityRow, buttons[FAINTER]);
        button(c, SMALLER, "−", false);
        button(c, BIGGER, "+", false);
        button(c, FAINTER, "−", false);
        button(c, STRONGER, "+", false);
        if (!buttons[PRESS].isEmpty()) {
            row(c, "Press", "", pressRow, buttons[PRESS]);
            button(c, PRESS, PRESSES[layout.press(selected)], false);
        }
        button(c, GROUP, TouchLayout.groupOf(selected) >= 0 ? "Put the four buttons together" : "Separate the four buttons", false);
        button(c, CHOOSE, "Choose buttons", false);
        button(c, REMOVE, "Remove", false);
        button(c, ADD, "Add a button", false);
        button(c, VIBRATE, layout.vibrate() ? "Vibration on" : "Vibration off", false);
        button(c, RESET, "Reset all", false);
        button(c, DONE, "Done", true);
    }

    private void row(Canvas c, String name, String value, float y, RectF before) {
        float u = layout.unit(), middle = y + u * 0.5f;
        label(c, name, bar.left + u * 0.35f, middle, u * 0.42f, 0xFFF3EEE8, Paint.Align.LEFT);
        label(c, value, before.left - u * 0.3f, middle, u * 0.42f, 0xFFB5AFB8, Paint.Align.RIGHT);
    }

    private void button(Canvas c, int i, String s, boolean main) {
        if (buttons[i].isEmpty()) return;
        float u = layout.unit();
        fill.setColor(main ? 0xFFF4A63F : 0xFF2E2931);
        c.drawRoundRect(buttons[i], u * 0.22f, u * 0.22f, fill);
        label(c, s, buttons[i].centerX(), buttons[i].centerY(), s.length() > 2 ? u * 0.38f : u * 0.6f, main ? 0xFF17131A : 0xFFF3EEE8,
                Paint.Align.CENTER);
    }

    private void label(Canvas c, String s, float x, float y, float size, int color, Paint.Align align) {
        text.setTextAlign(align);
        text.setColor(color);
        TouchArt.label(c, s, x, y, size, text);
    }
}
