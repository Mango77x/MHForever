package io.github.mango77x.mhforever;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;

// The copy of the last game's log that the player shares (LauncherBridge.shareLog), for the app they send it with. Nothing
// else can be read through it, and only by an app that was given the address.
public final class LogProvider extends ContentProvider {
    private static final String NAME = "game.log";

    static File file(Context c) {
        return new File(new File(c.getCacheDir(), "shared"), NAME);
    }

    static Uri address(Context c) {
        return Uri.parse("content://" + c.getPackageName() + ".log/" + NAME);
    }

    private File asked(Uri uri) throws FileNotFoundException {
        Context c = getContext();
        if (c == null || !address(c).equals(uri)) throw new FileNotFoundException(String.valueOf(uri));
        return file(c);
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) throw new FileNotFoundException("read only");
        return ParcelFileDescriptor.open(asked(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] columns, String selection, String[] arguments, String order) {
        final File log;
        try {
            log = asked(uri);
        } catch (FileNotFoundException e) {
            return null;
        }
        String[] wanted = columns != null ? columns : new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor out = new MatrixCursor(wanted, 1);
        Object[] row = new Object[wanted.length];
        for (int i = 0; i < wanted.length; i++) {
            if (OpenableColumns.DISPLAY_NAME.equals(wanted[i])) row[i] = NAME;
            else if (OpenableColumns.SIZE.equals(wanted[i])) row[i] = log.length();
        }
        out.addRow(row);
        return out;
    }

    @Override
    public String getType(Uri uri) {
        return "text/plain";
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int delete(Uri uri, String selection, String[] arguments) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] arguments) {
        throw new UnsupportedOperationException();
    }
}
