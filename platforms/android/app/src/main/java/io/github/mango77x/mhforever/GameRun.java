package io.github.mango77x.mhforever;

import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

// A run of a game program, as the launcher asked for it (platform.cpp, Process::start on Android): the library, its
// arguments, the folder it runs in, where its output goes and where its exit code goes.
final class GameRun {
    static final String LIBRARY = "library";
    static final String ARGS = "args";
    static final String ENV = "env"; // NAME=VALUE pairs for the program's environment (the RetroAchievements sign-in)
    static final String CWD = "cwd";
    static final String LOG = "log";
    static final String STATUS = "status";

    private GameRun() {}

    // platforms/android/sdl_main.c changes to MHF_CWD and sends the output to MHF_LOG before the game's main().
    static void prepare(String cwd, String log, String[] env) {
        try {
            Os.setenv("MHF_CWD", cwd != null ? cwd : "", true);
            Os.setenv("MHF_LOG", log != null ? log : "", true);
            if (env != null) {
                for (String pair : env) {
                    int eq = pair.indexOf('=');
                    if (eq > 0) Os.setenv(pair.substring(0, eq), pair.substring(eq + 1), true);
                }
            }
        } catch (ErrnoException e) {
            Log.w("MHForever", "setenv", e);
        }
    }

    // The launcher waits for this file; it is written whole (renamed into place).
    static void finish(String status, int code) {
        if (status == null || status.isEmpty()) return;
        File target = new File(status);
        File partial = new File(status + ".part");
        try (FileOutputStream out = new FileOutputStream(partial)) {
            out.write(Integer.toString(code).getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            Log.e("MHForever", "could not write " + status, e);
            return;
        }
        if (!partial.renameTo(target)) Log.e("MHForever", "could not write " + status);
    }

    // libmhfu.so -> mhfu, as SDL's loadLibrary wants it.
    static String libraryName(String path) {
        String name = new File(path).getName();
        if (name.startsWith("lib")) name = name.substring(3);
        if (name.endsWith(".so")) name = name.substring(0, name.length() - 3);
        return name;
    }
}
