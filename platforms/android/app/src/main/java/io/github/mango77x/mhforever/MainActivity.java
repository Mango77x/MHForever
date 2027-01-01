package io.github.mango77x.mhforever;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

// The launcher: the same UI as the desktop's window (launcher/ui), served from the app's assets, with the page's mhf_*
// functions answered by libmhforever.so (LauncherBridge, NativeLauncher).
public class MainActivity extends Activity {
    private static final String TAG = "MHForever";
    // The address the UI is served at (a name Android keeps for apps' own assets; nothing goes to the network).
    static final String HOST = "appassets.androidplatform.net";

    private WebView web;
    private LauncherBridge bridge;

    private static final int PICK_PICTURE = 4201; // LauncherBridge's own start at 4101
    private ValueCallback<Uri[]> picture; // what waits for the picture being chosen

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (!isTaskRoot()) {
            finish(); // started over the running app (an installer's "Open" does): that one, or its game, stays
            return;
        }
        AppFiles.update(this);
        File external = getExternalFilesDir(null); // Android/data/<app>/files: the player can reach it over USB
        File root = external != null ? external : getFilesDir();
        File data = new File(root, "data");
        File saves = new File(root, "saves");
        data.mkdirs();
        saves.mkdirs();
        AppFiles.clearPicked(this, data);

        web = new WebView(this);
        web.setBackgroundColor(0xFF0B0C10);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(true); // the picture chosen for a cover is a content: file, which the page reads
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setUseWideViewPort(true); // the page's viewport (viewport()) sets its size
        s.setLoadWithOverviewMode(true);
        bridge = new LauncherBridge(this, web);
        web.addJavascriptInterface(bridge.page(), "MHFNative");
        web.setWebViewClient(new WebViewClient() {
            @Override
            public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                Uri url = request.getUrl();
                if (!HOST.equals(url.getHost())) return null;
                return serve(url.getPath());
            }

            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                Uri url = request.getUrl();
                if (HOST.equals(url.getHost())) return false;
                try {
                    // Links open in the browser, in a task of its own: the app's icon still opens the app.
                    startActivity(new Intent(Intent.ACTION_VIEW, url).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                } catch (Exception e) {
                    Log.w(TAG, "no app opens " + url, e);
                }
                return true;
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            // The page's own <input type="file">: the picture of a cover or a banner (ImageCrop.tsx).
            @Override
            public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> chosen, FileChooserParams params) {
                if (picture != null) picture.onReceiveValue(null);
                picture = chosen;
                try {
                    startActivityForResult(new Intent(Intent.ACTION_GET_CONTENT).addCategory(Intent.CATEGORY_OPENABLE)
                            .setType("image/*"), PICK_PICTURE);
                } catch (Exception e) {
                    Log.w(TAG, "no app gives a picture", e);
                    picture = null;
                    return false;
                }
                return true;
            }
        });
        setContentView(web);
        keepOffCutout(web);

        bridge.setDataDir(data);
        if (!NativeLauncher.start(bridge, getFilesDir().getPath(), getApplicationInfo().nativeLibraryDir, data.getPath(),
                saves.getPath())) {
            Log.e(TAG, "the launcher did not start");
        }
        web.loadUrl("https://" + HOST + "/index.html");
    }

    // The UI's files; index.html gets the script that defines the mhf_* functions before the UI's own script runs.
    private WebResourceResponse serve(String path) {
        if (path == null || path.equals("/")) path = "/index.html";
        if (path.contains("..")) return notFound();
        try (InputStream in = getAssets().open("ui" + path)) {
            byte[] bytes = readAll(in);
            String mime = mimeOf(path);
            if (path.equals("/index.html")) {
                String html = new String(bytes, StandardCharsets.UTF_8)
                        .replace("content=\"width=device-width, initial-scale=1\"", "content=\"" + viewport() + "\"");
                int head = html.indexOf("<head>");
                String script = "<script>" + bridge.pageScript() + "</script>";
                html = head >= 0 ? html.substring(0, head + 6) + script + html.substring(head + 6) : script + html;
                bytes = html.getBytes(StandardCharsets.UTF_8);
            }
            return new WebResourceResponse(mime, "utf-8", new ByteArrayInputStream(bytes));
        } catch (IOException e) {
            return notFound();
        }
    }

    // The UI is laid out for a window of at least 960 x 640 (launcher/native/main.cpp). A phone held sideways is wide
    // but short in CSS pixels, so the page is drawn at a width that leaves it about 620 pixels high, never smaller
    // than the device's own pixels allow.
    private String viewport() {
        android.util.DisplayMetrics m = getResources().getDisplayMetrics();
        int longSide = Math.max(m.widthPixels, m.heightPixels);
        int shortSide = Math.min(m.widthPixels, m.heightPixels);
        float scale = Math.min(m.density, shortSide / 620f); // device pixels per CSS pixel
        if (scale <= 0) return "width=device-width, initial-scale=1";
        int width = Math.max(960, Math.round(longSide / scale));
        return "width=" + width;
    }

    private static WebResourceResponse notFound() {
        WebResourceResponse r = new WebResourceResponse("text/plain", "utf-8", new ByteArrayInputStream(new byte[0]));
        r.setStatusCodeAndReasonPhrase(404, "Not Found");
        return r;
    }

    private static String mimeOf(String path) {
        if (path.endsWith(".html")) return "text/html";
        if (path.endsWith(".js")) return "text/javascript";
        if (path.endsWith(".css")) return "text/css";
        if (path.endsWith(".svg")) return "image/svg+xml";
        if (path.endsWith(".png")) return "image/png";
        if (path.endsWith(".jpg")) return "image/jpeg";
        if (path.endsWith(".woff2")) return "font/woff2";
        return "application/octet-stream";
    }

    static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[65536];
        for (int n; (n = in.read(buffer)) > 0;) out.write(buffer, 0, n);
        return out.toByteArray();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == PICK_PICTURE) {
            if (picture != null) picture.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(resultCode, data));
            picture = null;
            return;
        }
        bridge.onActivityResult(requestCode, resultCode, data);
    }

    // Back leaves the launcher running behind, as Home does: a game it started keeps reporting to it.
    @Override
    public void onBackPressed() {
        moveTaskToBack(true);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars(getWindow());
    }

    @Override
    protected void onDestroy() {
        if (bridge != null) bridge.detach();
        if (web != null) web.destroy();
        super.onDestroy();
    }

    // Keeps a view off the screen's cutout (a notch, a camera), at one end of a phone held sideways. From Android 15 on,
    // an app's window goes under it.
    static void keepOffCutout(View view) {
        if (Build.VERSION.SDK_INT < 28) return;
        view.setOnApplyWindowInsetsListener((v, insets) -> {
            DisplayCutout cutout = insets.getDisplayCutout();
            int left = cutout != null ? cutout.getSafeInsetLeft() : 0;
            int right = cutout != null ? cutout.getSafeInsetRight() : 0;
            ViewGroup.MarginLayoutParams p = (ViewGroup.MarginLayoutParams) v.getLayoutParams();
            if (p.leftMargin != left || p.rightMargin != right) {
                p.setMargins(left, 0, right, 0);
                v.setLayoutParams(p);
            }
            return v.onApplyWindowInsets(insets);
        });
    }

    // The picture also on the side of a camera notch: SDL asks for that with a value only Android 11 knows, and Android 9
    // and 10 then keep a black band on the notch's side. The touch controls stay off it (keepOffCutout).
    static void useCutout(Window w) {
        if (Build.VERSION.SDK_INT < 28) return;
        WindowManager.LayoutParams a = w.getAttributes();
        if (a.layoutInDisplayCutoutMode == WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES) return;
        a.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        w.setAttributes(a);
    }

    static void hideSystemBars(Window w) {
        if (Build.VERSION.SDK_INT >= 30) {
            w.setDecorFitsSystemWindows(false);
            WindowInsetsController c = w.getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            w.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
    }

    // What the game programs read from their own folder (assets/app: the fonts), copied into the app's files once per
    // installed version: the launcher's programs_dir() is <files>/app.
    static final class AppFiles {
        private AppFiles() {}

        static void update(Activity a) {
            File app = new File(a.getFilesDir(), "app");
            File stamp = new File(app, ".version");
            String version;
            try {
                PackageInfo info = a.getPackageManager().getPackageInfo(a.getPackageName(), 0);
                version = info.getLongVersionCode() + "-" + info.lastUpdateTime;
            } catch (PackageManager.NameNotFoundException e) {
                version = "unknown";
            }
            if (version.equals(readText(stamp))) return;
            deleteTree(app);
            try {
                copyAssets(a.getAssets(), "app", app);
                try (OutputStream out = new FileOutputStream(stamp)) {
                    out.write(version.getBytes(StandardCharsets.UTF_8));
                }
            } catch (IOException e) {
                Log.e(TAG, "could not copy the app's files", e);
            }
        }

        // What earlier picks left: the folders copied into the cache, the files copied into the data folder.
        static void clearPicked(Activity a, File data) {
            // Not on the screen's thread: it can be gigabytes (a disc image, or the texture packs picked with 0.16.0).
            List<File> old = new ArrayList<>();
            for (File folder : new File[] {new File(a.getCacheDir(), "picked"), new File(data, LauncherBridge.INCOMING)}) {
                File[] picks = folder.listFiles();
                if (picks != null) old.addAll(Arrays.asList(picks));
            }
            if (old.isEmpty()) return;
            new Thread(() -> {
                for (File pick : old) deleteTree(pick);
            }, "MHForever clean-up").start();
        }

        private static void copyAssets(AssetManager assets, String path, File to) throws IOException {
            String[] children = assets.list(path);
            if (path.equals("app") && (children == null || children.length == 0)) { // an app with no game in it
                to.mkdirs();
                return;
            }
            if (children == null || children.length == 0) {
                try (InputStream in = assets.open(path); OutputStream out = new FileOutputStream(to)) {
                    byte[] buffer = new byte[65536];
                    for (int n; (n = in.read(buffer)) > 0;) out.write(buffer, 0, n);
                }
                return;
            }
            to.mkdirs();
            for (String child : children) copyAssets(assets, path + "/" + child, new File(to, child));
        }

        static void deleteTree(File f) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) deleteTree(c);
            }
            f.delete();
        }

        private static String readText(File f) {
            try (InputStream in = new java.io.FileInputStream(f)) {
                return new String(readAll(in), StandardCharsets.UTF_8);
            } catch (IOException e) {
                return "";
            }
        }
    }
}
