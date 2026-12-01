/* SPDX-License-Identifier: MIT */
package org.svbox.ime;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.List;

/**
 * Serves HarmonyOS-picked files (in_<reqId>/<name>) and writable export targets
 * (save_<reqId>/<name>) under content://org.svbox.ime.bridge/<bucket>/<name>.
 */
public class BridgeFileProvider extends ContentProvider {
    private static final String[] DEFAULT_PROJECTION = new String[] {
        "_display_name", "_size"
    };

    private Handler closeHandler;

    @Override
    public boolean onCreate() {
        closeHandler = new Handler(Looper.getMainLooper());
        return true;
    }

    private File resolveFile(Uri uri) throws FileNotFoundException {
        if (uri == null) {
            throw new FileNotFoundException("Null URI");
        }
        List<String> segs = uri.getPathSegments();
        if (segs == null || segs.size() != 2) {
            throw new FileNotFoundException("Invalid bridge URI: " + uri);
        }
        String bucket = segs.get(0);
        String name = segs.get(1);
        if (bucket == null || name == null
                || (!bucket.startsWith("in_") && !bucket.startsWith("save_"))
                || bucket.contains("..") || bucket.contains("/") || bucket.contains("\\")
                || name.contains("..") || name.contains("/") || name.contains("\\")) {
            throw new FileNotFoundException("Forbidden bridge path: " + uri);
        }
        return new File(new File(BridgeIpc.BRIDGE_ROOT, bucket), name);
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        try {
            File f = resolveFile(uri);
            String[] cols = (projection != null && projection.length > 0) ? projection : DEFAULT_PROJECTION;
            MatrixCursor cursor = new MatrixCursor(cols);
            Object[] row = new Object[cols.length];
            for (int i = 0; i < cols.length; i++) {
                String c = cols[i];
                if ("_display_name".equals(c)) {
                    row[i] = f.getName();
                } else if ("_size".equals(c)) {
                    row[i] = Long.valueOf(f.exists() ? f.length() : 0L);
                } else if ("mime_type".equals(c)) {
                    row[i] = BridgeIpc.guessMimeFromName(f.getName());
                } else {
                    row[i] = null;
                }
            }
            cursor.addRow(row);
            return cursor;
        } catch (Throwable t) {
            Log.w(BridgeIpc.TAG, "query failed for " + uri + ": " + t);
            return new MatrixCursor(DEFAULT_PROJECTION);
        }
    }

    @Override
    public String getType(Uri uri) {
        try {
            File f = resolveFile(uri);
            return BridgeIpc.guessMimeFromName(f.getName());
        } catch (Throwable t) {
            return "application/octet-stream";
        }
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        return null;
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        try {
            File f = resolveFile(uri);
            return f.delete() ? 1 : 0;
        } catch (Throwable t) {
            return 0;
        }
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        return 0;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        final File f = resolveFile(uri);
        final String m = (mode != null) ? mode : "r";
        final boolean isWrite = m.contains("w");
        int pfdMode;
        if (isWrite) {
            pfdMode = m.contains("r")
                    ? ParcelFileDescriptor.MODE_READ_WRITE
                    : ParcelFileDescriptor.MODE_WRITE_ONLY;
            pfdMode |= ParcelFileDescriptor.MODE_CREATE;
            if (m.contains("t")) {
                pfdMode |= ParcelFileDescriptor.MODE_TRUNCATE;
            } else if (m.contains("a")) {
                pfdMode |= ParcelFileDescriptor.MODE_APPEND;
            }
            File parent = f.getParentFile();
            if (parent != null && !parent.exists()) {
                parent.mkdirs();
            }
        } else {
            pfdMode = ParcelFileDescriptor.MODE_READ_ONLY;
            if (!f.exists()) {
                throw new FileNotFoundException("Bridge file missing: " + f.getAbsolutePath());
            }
        }

        List<String> segs = uri.getPathSegments();
        final String bucket = (segs != null && segs.size() >= 1) ? segs.get(0) : "";
        final String name = f.getName();

        if (isWrite && bucket.startsWith("save_")) {
            final String reqId = bucket.substring("save_".length());
            final String rel = bucket + "/" + name;
            try {
                return ParcelFileDescriptor.open(f, pfdMode, closeHandler, new ParcelFileDescriptor.OnCloseListener() {
                    @Override
                    public void onClose(IOException e) {
                        if (e != null) {
                            Log.w(BridgeIpc.TAG, "save FD closed with error: " + e);
                            return;
                        }
                        if (!f.exists() || f.length() <= 0) {
                            return;
                        }
                        final String mime = BridgeIpc.guessMimeFromName(name);
                        final String payload = "{\"reqId\":" + BridgeIpc.jsonStr(reqId)
                                + ",\"rel\":" + BridgeIpc.jsonStr(rel)
                                + ",\"name\":" + BridgeIpc.jsonStr(name)
                                + ",\"mime\":" + BridgeIpc.jsonStr(mime)
                                + "}";
                        Thread t = new Thread(new Runnable() {
                            @Override
                            public void run() {
                                BridgeIpc.sendCommand("BRIDGE_SAVE_DONE", payload);
                            }
                        }, "svbox-save-done");
                        t.setDaemon(true);
                        t.start();
                    }
                });
            } catch (IOException ioe) {
                FileNotFoundException fnfe = new FileNotFoundException(ioe.getMessage());
                fnfe.initCause(ioe);
                throw fnfe;
            }
        }

        return ParcelFileDescriptor.open(f, pfdMode);
    }
}
