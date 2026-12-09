package io.github.mango77x.mhforever;

// libmhforever.so (launcher/native/android_bridge.cpp): the launcher's work, the same as on the desktop.
final class NativeLauncher {
    static {
        System.loadLibrary("mhforever");
    }

    private NativeLauncher() {}

    // `base` holds the app's files (app/fonts), `libraries` the game programs, `data` and `saves` the player's. Called
    // again by a new MainActivity, it keeps the launcher and talks to the new bridge.
    static native boolean start(LauncherBridge bridge, String base, String libraries, String data, String saves);

    // The names of the page's functions (mhf_getState...).
    static native String[] functions();

    // A call of the page: answered later through window.__mhfAnswer(id, reply).
    static native void call(String name, String id, String request);
}
