package io.github.mango77x.mhforever;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.util.Log;
import android.webkit.JavascriptInterface;
import android.webkit.WebView;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

// What the launcher's native side asks of the app (launcher/native/android_bridge.cpp calls these methods from its own
// threads): running script in the page, the system's pickers, the clipboard and starting a game.
final class LauncherBridge {
    private static final String TAG = "MHForever";
    private static final int PICK_FILE = 4101;
    private static final int PICK_FOLDER = 4102;
    private static final int SAVE_FILE = 4103;

    // The data folder's incoming/: a picked file is copied there under its own name, since the app cannot open the
    // original by path. The launcher moves a disc image on from there into its game's folder (install::InstallOptions).
    static final String INCOMING = "incoming";

    private volatile MainActivity activity;
    private volatile WebView web;
    private volatile File dataDir;
    // save_file: the file the launcher writes, and the document it goes to when it is done (finishSave).
    private final Map<String, Uri> saving = new HashMap<>();

    private final Object lock = new Object();
    private int waiting;
    private boolean answered;
    private Intent answer;

    LauncherBridge(MainActivity activity, WebView web) {
        this.activity = activity;
        this.web = web;
    }

    void setDataDir(File data) {
        dataDir = data;
    }

    void detach() {
        activity = null;
        web = null;
        deliver(waiting, null); // a pick in progress ends with nothing chosen
    }

    // The page's side: window.MHFNative.call(name, id, JSON of the arguments).
    final class Page {
        @JavascriptInterface
        public void call(String name, String id, String request) {
            NativeLauncher.call(name, id, request);
        }
    }

    Page page() {
        return new Page();
    }

    // Defines the page's mhf_* functions as the desktop's web view does (webview_bind): each returns a promise of the
    // JSON reply, settled by window.__mhfAnswer(id, reply).
    String pageScript() {
        StringBuilder names = new StringBuilder();
        for (String f : NativeLauncher.functions()) {
            if (names.length() > 0) names.append(',');
            names.append('"').append(f).append('"');
        }
        return "(function(){var pending={},next=0;"
                + "window.__mhfAnswer=function(id,value){var p=pending[id];if(p){delete pending[id];p(value);}};"
                + "[" + names + "].forEach(function(name){window[name]=function(){"
                + "var args=Array.prototype.slice.call(arguments);"
                + "return new Promise(function(resolve){var id=String(++next);pending[id]=resolve;"
                + "MHFNative.call(name,id,JSON.stringify(args));});};});"
                + "window.__mhfPlatform='android';})();";
    }

    // ---------------------------------------------------------------- called by the native side

    void eval(String js) {
        Activity a = activity;
        WebView w = web;
        if (a == null || w == null) return;
        a.runOnUiThread(() -> {
            if (web != null) web.evaluateJavascript(js, null);
        });
    }

    String pickFile(String title, String[] patterns) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*"); // disc images have no reliable type
        Intent result = waitFor(i, PICK_FILE);
        MainActivity a = activity;
        File data = dataDir;
        if (result == null || result.getData() == null || a == null || data == null) return null;
        Uri uri = result.getData();
        ContentResolver resolver = a.getContentResolver();
        String name = safeName(displayName(resolver, uri), "file");
        File folder = new File(data, INCOMING);
        MainActivity.AppFiles.deleteTree(folder); // one pick at a time: the last one is done with
        File to = new File(new File(folder, Long.toString(System.currentTimeMillis())), name);
        // A disc has gigabytes: the page shows how far it is, as it then does while the launcher checks the copy.
        boolean disc = Arrays.asList(patterns).contains("*.iso");
        long size = disc ? size(resolver, uri) : 0;
        if (size > data.getUsableSpace()) {
            pageEvent("verifyFailed", "message", "There is not enough free space: this file needs "
                    + String.format(Locale.ROOT, "%.1f GB.", size / 1e9));
            return null;
        }
        try {
            File parent = to.getParentFile();
            if (parent == null || (!parent.isDirectory() && !parent.mkdirs())) throw new IOException("cannot create " + parent);
            try (InputStream in = resolver.openInputStream(uri); OutputStream out = new FileOutputStream(to)) {
                if (in == null) throw new IOException("cannot read " + uri);
                if (disc) copyDisc(in, out, size, name);
                else copy(in, out);
            }
            return to.getPath();
        } catch (IOException | SecurityException e) {
            Log.e(TAG, "could not copy " + uri, e);
            MainActivity.AppFiles.deleteTree(to.getParentFile());
            if (disc) pageEvent("verifyFailed", "message", "The file could not be copied into the app.");
            return null;
        }
    }

    private void copyDisc(InputStream in, OutputStream out, long size, String name) throws IOException {
        byte[] buffer = buffers.get();
        long done = 0, told = 0;
        for (int n; (n = in.read(buffer)) > 0; done += n) {
            long now = SystemClock.uptimeMillis();
            if (now - told >= 100) {
                told = now;
                pageEvent("verify", "phase", "copying", "file", name, "progress", size > 0 ? Math.min(1.0, (double) done / size) : 0.0);
            }
            out.write(buffer, 0, n);
        }
    }

    // An event for the page, as the launcher's own (App::emit in launcher/native/app.cpp): pairs of a name and a value.
    private void pageEvent(String type, Object... pairs) {
        try {
            JSONObject e = new JSONObject().put("type", type);
            for (int i = 0; i + 1 < pairs.length; i += 2) e.put((String) pairs[i], pairs[i + 1]);
            eval("window.__mhfEvent(" + e + ")");
        } catch (JSONException e) {
            Log.w(TAG, "no event " + type, e);
        }
    }

    String saveFile(String title, String name) {
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(name.endsWith(".json") ? "application/json" : "application/octet-stream");
        i.putExtra(Intent.EXTRA_TITLE, name);
        Intent result = waitFor(i, SAVE_FILE);
        MainActivity a = activity;
        if (result == null || result.getData() == null || a == null) return null;
        File to = new File(new File(new File(a.getCacheDir(), "picked"), Long.toString(System.currentTimeMillis())),
                safeName(name, "file"));
        File parent = to.getParentFile();
        if (parent == null || (!parent.isDirectory() && !parent.mkdirs())) return null;
        synchronized (saving) {
            saving.put(to.getPath(), result.getData());
        }
        return to.getPath();
    }

    // The launcher has written the file saveFile gave it: it goes to the document the player chose.
    boolean finishSave(String path) {
        Uri uri;
        synchronized (saving) {
            uri = saving.remove(path);
        }
        MainActivity a = activity;
        if (uri == null || a == null) return false;
        File from = new File(path);
        try (InputStream in = new java.io.FileInputStream(from); OutputStream out = a.getContentResolver().openOutputStream(uri, "wt")) {
            if (out == null) throw new IOException("cannot write " + uri);
            copy(in, out);
            return true;
        } catch (IOException | SecurityException e) {
            Log.e(TAG, "could not write " + uri, e);
            return false;
        } finally {
            MainActivity.AppFiles.deleteTree(from.getParentFile());
        }
    }

    // A folder is copied into the app's cache (the launcher reads folders by path): saves, FDXDAT. Not a texture pack,
    // whose gigabytes would be copied twice: pickTree, listTree and copyDocument.
    String pickFolder(String title) {
        Intent result = waitFor(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER);
        MainActivity a = activity;
        if (result == null || result.getData() == null || a == null) return null;
        Uri tree = result.getData();
        ContentResolver resolver = a.getContentResolver();
        String root = DocumentsContract.getTreeDocumentId(tree);
        String name = displayName(resolver, DocumentsContract.buildDocumentUriUsingTree(tree, root));
        File to = new File(new File(new File(a.getCacheDir(), "picked"), Long.toString(System.currentTimeMillis())),
                name == null || name.isEmpty() ? "folder" : name);
        try {
            copyTree(resolver, tree, root, to);
            return to.getPath();
        } catch (IOException e) {
            Log.e(TAG, "could not copy the folder", e);
            return null;
        }
    }

    // The address of the folder the player chooses; null when none was.
    String pickTree(String title) {
        Intent result = waitFor(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER);
        return result != null && result.getData() != null ? result.getData().toString() : null;
    }

    // Every file in that folder and the ones inside it, three strings each: its id, its path in the folder, its size.
    // Null when it cannot be read.
    String[] listTree(String folder) {
        ContentResolver resolver = resolver();
        if (resolver == null) return null;
        Uri tree = Uri.parse(folder);
        List<String> files = new ArrayList<>();
        ArrayDeque<String[]> folders = new ArrayDeque<>(); // id, path
        String[] columns = {DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE};
        try {
            folders.add(new String[] {DocumentsContract.getTreeDocumentId(tree), ""});
            while (!folders.isEmpty()) {
                String[] next = folders.poll();
                Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, next[0]);
                try (Cursor c = resolver.query(children, columns, null, null, null)) {
                    if (c == null) return null;
                    while (c.moveToNext()) {
                        String name = c.getString(1);
                        if (name == null || name.isEmpty() || name.contains("/") || name.equals("..")) continue;
                        if (DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2))) {
                            folders.add(new String[] {c.getString(0), next[1] + name + "/"});
                        } else {
                            files.add(c.getString(0));
                            files.add(next[1] + name);
                            files.add(Long.toString(c.getLong(3)));
                        }
                    }
                }
            }
            return files.toArray(new String[0]);
        } catch (RuntimeException e) {
            Log.e(TAG, "could not read the folder " + folder, e);
            return null;
        }
    }

    // Copies one of them to a path: empty when it did, else what went wrong.
    String copyDocument(String folder, String id, String to) {
        ContentResolver resolver = resolver();
        if (resolver == null) return "the launcher is closing";
        Uri file = DocumentsContract.buildDocumentUriUsingTree(Uri.parse(folder), id);
        try (InputStream in = resolver.openInputStream(file); OutputStream out = new FileOutputStream(to)) {
            if (in == null) return "it cannot be read";
            copy(in, out);
            return "";
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "could not copy " + file, e);
            return String.valueOf(e.getMessage());
        }
    }

    // The app's own files (assets), which the native side reads itself (android_bridge.cpp, copy_asset).
    android.content.res.AssetManager assets() {
        MainActivity a = activity;
        return a != null ? a.getApplicationContext().getAssets() : null;
    }

    private ContentResolver resolver() {
        MainActivity a = activity;
        return a != null ? a.getContentResolver() : null;
    }

    // Copies a folder of the app's (a game's saves) into one the player chooses, as `name`: uninstalling the app deletes
    // the app's own. Null when nothing was chosen, empty when it was copied, else what went wrong.
    String exportFolder(String folder, String name) {
        Intent result = waitFor(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER);
        MainActivity a = activity;
        if (result == null || result.getData() == null || a == null) return null;
        Uri tree = result.getData();
        ContentResolver resolver = a.getContentResolver();
        try {
            copyOut(resolver, DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree)), new File(folder), name);
            return "";
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "could not copy " + folder, e);
            return "The saves could not be copied there. Choose another folder.";
        }
    }

    private static void copyOut(ContentResolver resolver, Uri parent, File from, String name) throws IOException {
        boolean folder = from.isDirectory();
        Uri made = DocumentsContract.createDocument(resolver, parent,
                folder ? DocumentsContract.Document.MIME_TYPE_DIR : "application/octet-stream", name);
        if (made == null) throw new IOException("cannot create " + name);
        if (folder) {
            File[] files = from.listFiles();
            if (files == null) throw new IOException("cannot read " + from);
            for (File f : files) {
                if (!f.getName().startsWith(".")) copyOut(resolver, made, f, f.getName());
            }
            return;
        }
        try (InputStream in = new java.io.FileInputStream(from); OutputStream out = resolver.openOutputStream(made)) {
            if (out == null) throw new IOException("cannot write " + made);
            copy(in, out);
        }
    }

    boolean copyText(String text) {
        MainActivity a = activity;
        if (a == null) return false;
        a.runOnUiThread(() -> {
            ClipboardManager clipboard = (ClipboardManager) a.getSystemService(Context.CLIPBOARD_SERVICE);
            if (clipboard != null) clipboard.setPrimaryClip(ClipData.newPlainText("MHForever", text));
        });
        return true;
    }

    // Offers the last game's log to the player's other apps, with what a report needs to say about the device above it: the
    // log itself is in a folder only this app sees. Empty when the system's list was shown, else what went wrong.
    String shareLog(String path, String version) {
        MainActivity a = activity;
        if (a == null) return "The launcher is closing.";
        File to = LogProvider.file(a);
        File parent = to.getParentFile();
        if (parent == null || (!parent.isDirectory() && !parent.mkdirs())) return "The log could not be read.";
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        ActivityManager manager = (ActivityManager) a.getSystemService(Context.ACTIVITY_SERVICE);
        if (manager != null) manager.getMemoryInfo(memory);
        String head = String.format(Locale.ROOT, "MHForever %s, %s %s, Android %s, %s, %.1f GB of memory, %.1f GB free\n\n", version,
                Build.MANUFACTURER, Build.MODEL, Build.VERSION.RELEASE, String.join(" ", Build.SUPPORTED_ABIS), memory.totalMem / 1e9,
                a.getFilesDir().getUsableSpace() / 1e9);
        try (InputStream in = new java.io.FileInputStream(path); OutputStream out = new FileOutputStream(to)) {
            out.write(head.getBytes(StandardCharsets.UTF_8));
            copy(in, out);
        } catch (IOException e) {
            Log.e(TAG, "could not copy " + path, e);
            return "The log could not be read.";
        }
        Uri address = LogProvider.address(a);
        Intent send = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_STREAM, address);
        send.setClipData(ClipData.newRawUri("game.log", address)); // the permission goes with it
        send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        a.runOnUiThread(() -> {
            try {
                a.startActivity(Intent.createChooser(send, "Share game log"));
            } catch (RuntimeException e) {
                Log.e(TAG, "no app to share with", e);
            }
        });
        return "";
    }

    // Starts a game program: GameActivity, or ToolService without a window. Null when it started, else why not.
    String startLibrary(String library, String[] args, String[] env, String cwd, String log, String status, boolean windowless) {
        MainActivity a = activity;
        if (a == null) return "The launcher is closing.";
        Intent i = new Intent(a, windowless ? ToolService.class : GameActivity.class);
        i.putExtra(GameRun.LIBRARY, library);
        i.putExtra(GameRun.ARGS, args);
        i.putExtra(GameRun.ENV, env);
        i.putExtra(GameRun.CWD, cwd);
        i.putExtra(GameRun.LOG, log);
        i.putExtra(GameRun.STATUS, status);
        try {
            if (windowless) {
                a.startService(i);
            } else {
                a.startActivity(i);
            }
            return null;
        } catch (RuntimeException e) {
            Log.e(TAG, "could not start " + library, e);
            return "The game could not be started (" + e.getMessage() + ").";
        }
    }

    void finish() {
        MainActivity a = activity;
        if (a != null) a.runOnUiThread(a::finish);
    }

    // ---------------------------------------------------------------- pickers

    // Shows the system's picker and waits for it (the launcher's thread waits, as the desktop's modal dialogs do).
    private Intent waitFor(Intent request, int code) {
        MainActivity a = activity;
        if (a == null) return null;
        synchronized (lock) {
            waiting = code;
            answered = false;
            answer = null;
        }
        a.runOnUiThread(() -> {
            try {
                a.startActivityForResult(request, code);
            } catch (ActivityNotFoundException e) {
                Log.e(TAG, "no picker", e);
                deliver(code, null);
            }
        });
        synchronized (lock) {
            while (!answered) {
                try {
                    lock.wait();
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    return null;
                }
            }
            return answer;
        }
    }

    void onActivityResult(int code, int resultCode, Intent data) {
        if (code == PICK_FILE || code == PICK_FOLDER || code == SAVE_FILE) deliver(code, resultCode == Activity.RESULT_OK ? data : null);
    }

    private void deliver(int code, Intent data) {
        synchronized (lock) {
            if (code != waiting) return;
            answered = true;
            answer = data;
            lock.notifyAll();
        }
    }

    private static String safeName(String name, String fallback) {
        if (name == null || name.isEmpty() || name.contains("/") || name.equals(".") || name.equals("..")) return fallback;
        return name;
    }

    private static final ThreadLocal<byte[]> buffers = ThreadLocal.withInitial(() -> new byte[1 << 18]);

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buffer = buffers.get();
        for (int n; (n = in.read(buffer)) > 0;) out.write(buffer, 0, n);
    }

    private static long size(ContentResolver resolver, Uri document) {
        try (Cursor c = resolver.query(document, new String[] {DocumentsContract.Document.COLUMN_SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getLong(0);
        } catch (RuntimeException e) {
            Log.w(TAG, "no size for " + document, e);
        }
        return 0;
    }

    private static String displayName(ContentResolver resolver, Uri document) {
        try (Cursor c = resolver.query(document, new String[] {DocumentsContract.Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (RuntimeException e) {
            Log.w(TAG, "no name for " + document, e);
        }
        return null;
    }

    private static void copyTree(ContentResolver resolver, Uri tree, String document, File to) throws IOException {
        if (!to.isDirectory() && !to.mkdirs()) throw new IOException("cannot create " + to);
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, document);
        String[] columns = {DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE};
        try (Cursor c = resolver.query(children, columns, null, null, null)) {
            if (c == null) return;
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                if (name == null || name.isEmpty() || name.contains("/") || name.equals("..")) continue;
                File target = new File(to, name);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2))) {
                    copyTree(resolver, tree, id, target);
                } else {
                    try (InputStream in = resolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, id));
                         OutputStream out = new FileOutputStream(target)) {
                        if (in == null) continue;
                        copy(in, out);
                    }
                }
            }
        }
    }
}
