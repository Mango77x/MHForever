package io.github.mango77x.mhforever;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;

// Moving and resizing the on-screen controls, over the game (the game's menu opens it): drag a control to move it, tap it
// to choose it, and the bar in the middle changes its size, how visible the controls are and the vibration.
final class TouchEditor {
    private static final int SMALLER = 0, BIGGER = 1, FAINTER = 2, STRONGER = 3, VIBRATE = 4, RESET = 5, DONE = 6, BUTTONS = 7;

    private final TouchLayout layout;
    private final Runnable done;
    private final RectF[] buttons = new RectF[BUTTONS];
    private final RectF bar = new RectF();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private int selected = TouchLayout.STICK;
    private int dragging = -1;
    private float gripX, gripY;

    TouchEditor(TouchLayout layout, Runnable done) {
        this.layout = layout;
        this.done = done;
        for (int i = 0; i < BUTTONS; ++i) buttons[i] = new RectF();
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
    }

    private void place(int w, int h) {
        float u = layout.unit(), cell = u * 1.15f, gap = u * 0.2f, row = u * 1.0f;
        float barW = cell * 6 + gap * 7, barH = u * 4.5f;
        bar.set((w - barW) / 2, (h - barH) / 2, (w + barW) / 2, (h + barH) / 2);
        float left = bar.left + gap, right = bar.right - gap, y = bar.top + u * 0.95f;
        buttons[SMALLER].set(right - cell * 2 - gap, y, right - cell - gap, y + row);
        buttons[BIGGER].set(right - cell, y, right, y + row);
        y += row + gap;
        buttons[FAINTER].set(right - cell * 2 - gap, y, right - cell - gap, y + row);
        buttons[STRONGER].set(right - cell, y, right, y + row);
        y += row + gap;
        float third = (right - left - gap * 2) / 3;
        buttons[VIBRATE].set(left, y, left + third, y + row);
        buttons[RESET].set(left + third + gap, y, left + third * 2 + gap, y + row);
        buttons[DONE].set(right - third, y, right, y + row);
    }

    void touch(MotionEvent e) {
        float x = e.getX(), y = e.getY();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                dragging = -1;
                for (int i = 0; i < BUTTONS; ++i) {
                    if (buttons[i].contains(x, y)) {
                        press(i);
                        return;
                    }
                }
                for (int i = 0; i < TouchLayout.COUNT; ++i) {
                    if (layout.rect(i).contains(x, y)) dragging = i; // the last one is drawn on top
                }
                if (dragging < 0) return;
                selected = dragging;
                gripX = x - layout.x(dragging);
                gripY = y - layout.y(dragging);
                break;
            case MotionEvent.ACTION_MOVE:
                if (dragging >= 0) layout.moveTo(dragging, x - gripX, y - gripY);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                dragging = -1;
                break;
            default:
                break;
        }
    }

    private void press(int button) {
        switch (button) {
            case SMALLER: layout.setSize(selected, layout.size(selected) - 0.1f); break;
            case BIGGER: layout.setSize(selected, layout.size(selected) + 0.1f); break;
            case FAINTER: layout.setOpacity(layout.opacity() - 0.1f); break;
            case STRONGER: layout.setOpacity(layout.opacity() + 0.1f); break;
            case VIBRATE: layout.setVibrate(!layout.vibrate()); break;
            case RESET: layout.reset(); break;
            case DONE: done.run(); break;
            default: break;
        }
    }

    void draw(Canvas c) {
        float u = layout.unit();
        place(c.getWidth(), c.getHeight());
        line.setStrokeWidth(u * 0.04f);
        line.setPathEffect(new DashPathEffect(new float[] {u * 0.2f, u * 0.14f}, 0));
        for (int i = 0; i < TouchLayout.COUNT; ++i) {
            line.setColor(i == selected ? 0xFFF4A63F : Color.argb(150, 255, 255, 255));
            c.drawRoundRect(layout.rect(i), u * 0.2f, u * 0.2f, line);
        }
        line.setPathEffect(null);
        fill.setColor(0xF017131A);
        c.drawRoundRect(bar, u * 0.35f, u * 0.35f, fill);
        label(c, "Drag a control to move it", bar.centerX(), bar.top + u * 0.5f, u * 0.36f, 0xFFB5AFB8, Paint.Align.CENTER);
        row(c, "Size", Math.round(layout.size(selected) * 100), buttons[SMALLER]);
        row(c, "Opacity", Math.round(layout.opacity() * 100), buttons[FAINTER]);
        button(c, SMALLER, "−", false);
        button(c, BIGGER, "+", false);
        button(c, FAINTER, "−", false);
        button(c, STRONGER, "+", false);
        button(c, VIBRATE, layout.vibrate() ? "Vibration on" : "Vibration off", false);
        button(c, RESET, "Reset", false);
        button(c, DONE, "Done", true);
    }

    private void row(Canvas c, String name, int percent, RectF at) {
        float u = layout.unit();
        label(c, name, bar.left + u * 0.35f, at.centerY(), u * 0.44f, 0xFFF3EEE8, Paint.Align.LEFT);
        label(c, percent + "%", at.left - u * 0.3f, at.centerY(), u * 0.44f, 0xFFB5AFB8, Paint.Align.RIGHT);
    }

    private void button(Canvas c, int i, String s, boolean main) {
        float u = layout.unit();
        fill.setColor(main ? 0xFFF4A63F : 0xFF2E2931);
        c.drawRoundRect(buttons[i], u * 0.22f, u * 0.22f, fill);
        label(c, s, buttons[i].centerX(), buttons[i].centerY(), s.length() > 2 ? u * 0.34f : u * 0.6f, main ? 0xFF17131A : 0xFFF3EEE8,
                Paint.Align.CENTER);
    }

    private void label(Canvas c, String s, float x, float y, float size, int color, Paint.Align align) {
        text.setTextAlign(align);
        text.setTextSize(size);
        text.setColor(color);
        c.drawText(s, x, y - (text.descent() + text.ascent()) / 2, text);
    }
}
