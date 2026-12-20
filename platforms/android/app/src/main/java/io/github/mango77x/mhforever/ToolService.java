package io.github.mango77x.mhforever;

import android.app.Service;
import android.content.Intent;
import android.os.IBinder;
import android.util.Log;

import org.libsdl.app.SDLActivity;

// A game program's work without its window, in a process of its own that ends with it: the wiki read from the
// player's copy (--extract-wiki, docs/17-wiki.md).
public class ToolService extends Service {
    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        final String library = intent.getStringExtra(GameRun.LIBRARY);
        final String[] args = intent.getStringArrayExtra(GameRun.ARGS);
        final String cwd = intent.getStringExtra(GameRun.CWD);
        final String log = intent.getStringExtra(GameRun.LOG);
        final String status = intent.getStringExtra(GameRun.STATUS);
        new Thread(() -> {
            int code = -1;
            try {
                System.load(library); // SDL's JNI_OnLoad registers its functions, nativeRunMain among them
                GameRun.prepare(cwd, log, intent.getStringArrayExtra(GameRun.ENV));
                code = SDLActivity.nativeRunMain(library, "SDL_main", args != null ? args : new String[0]);
            } catch (Throwable t) {
                Log.e("MHForever", "the tool failed", t);
            }
            GameRun.finish(status, code);
            System.exit(0);
        }, "MHForever tool").start();
        return START_NOT_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
