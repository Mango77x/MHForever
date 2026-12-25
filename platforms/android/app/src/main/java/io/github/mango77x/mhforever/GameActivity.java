package io.github.mango77x.mhforever;

import android.content.Intent;
import android.os.Bundle;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;

import org.libsdl.app.SDLActivity;

// A game: SDL's activity running SDL_main from the game's library (cmake/game_program.cmake, games/*/host/main.cpp) with
// the arguments the launcher planned (launcher.cpp, plan_launch), in a process of its own that ends with the game.
public class GameActivity extends SDLActivity {
    private TouchControls touch;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (mBrokenLibraries) return;
        MainActivity.hideSystemBars(getWindow());
        MainActivity.useCutout(getWindow());
        touch = new TouchControls(this);
        addContentView(touch, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        MainActivity.keepOffCutout(touch);
    }

    private String extra(String name) {
        Intent i = getIntent();
        String v = i != null ? i.getStringExtra(name) : null;
        return v != null ? v : "";
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {GameRun.libraryName(extra(GameRun.LIBRARY))};
    }

    @Override
    protected String getMainSharedObject() {
        return extra(GameRun.LIBRARY);
    }

    @Override
    protected String[] getArguments() {
        Intent i = getIntent();
        String[] args = i != null ? i.getStringArrayExtra(GameRun.ARGS) : null;
        return args != null ? args : new String[0];
    }

    @Override
    protected void main() {
        Intent i = getIntent();
        GameRun.prepare(extra(GameRun.CWD), extra(GameRun.LOG), i != null ? i.getStringArrayExtra(GameRun.ENV) : null);
        int code = SDLActivity.nativeRunMain(getMainSharedObject(), getMainFunction(), getArguments());
        GameRun.finish(extra(GameRun.STATUS), code);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        // The game's globals live as long as its process: the next start gets a fresh one.
        if (isFinishing()) System.exit(0);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            MainActivity.hideSystemBars(getWindow());
            MainActivity.useCutout(getWindow());
        }
    }

    private static boolean fromController(InputEvent event) {
        int s = event.getSource();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private boolean endedEdit; // Back ended the editing of the touch controls and is still held

    // Back opens the game's menu (SDL_HINT_ANDROID_TRAP_BACK_BUTTON, core/host/sdl_host.cpp). Handhelds with a built-in
    // controller send it from the controller, which SDL would take as the controller's Back button: it goes on as the
    // key, whatever its source.
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (touch != null && fromController(event)) touch.controllerUsed(); // the touch controls step aside
        int code = event.getKeyCode();
        // The Odin's back buttons (BUTTON_C and BUTTON_Z in its key layout): the paddles, bindable in the Controls tab.
        if (touch != null && (code == KeyEvent.KEYCODE_BUTTON_C || code == KeyEvent.KEYCODE_BUTTON_Z)) {
            if (event.getRepeatCount() == 0) {
                touch.setPaddle(code == KeyEvent.KEYCODE_BUTTON_C ? TouchControls.LEFT_PADDLE : TouchControls.RIGHT_PADDLE,
                        event.getAction() == KeyEvent.ACTION_DOWN);
            }
            return true;
        }
        if (code == KeyEvent.KEYCODE_BACK && event.getAction() == KeyEvent.ACTION_DOWN && touch != null && touch.editing()) {
            touch.endEdit();
            endedEdit = true; // and its release is not the game's either
            return true;
        }
        if (code == KeyEvent.KEYCODE_BACK && endedEdit) {
            if (event.getAction() == KeyEvent.ACTION_UP) endedEdit = false;
            return true;
        }
        if (code == KeyEvent.KEYCODE_BACK && fromController(event)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
            } else if (event.getAction() == KeyEvent.ACTION_UP) {
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK);
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (touch != null && fromController(event)) touch.controllerUsed();
        return super.dispatchGenericMotionEvent(event);
    }
}
