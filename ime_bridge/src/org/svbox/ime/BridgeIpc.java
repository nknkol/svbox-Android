/* SPDX-License-Identifier: MIT */
package org.svbox.ime;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.net.Uri;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Base64;
import java.util.Locale;

/**
 * Shared IPC & file staging helper for ShareBridgeActivity, SafBridgeActivity,
 * and BridgeFileProvider. Communicates with SvboxWmAgent over @svbox_bridge
 * and exchanges staged files via /ipc/host_bridge.
 */
final class BridgeIpc {
    static final String TAG = "SvboxBridge";
    static final String BRIDGE_SOCK = "svbox_bridge";
    static final String BRIDGE_ROOT = "/ipc/host_bridge";
    static final String PROVIDER_AUTHORITY = "org.svbox.ime.bridge";

    private BridgeIpc() {}

    static boolean sendCommand(String cmd, String jsonPayload) {
        LocalSocket sock = null;
        try {
            sock = new LocalSocket();
            sock.connect(new LocalSocketAddress(BRIDGE_SOCK, LocalSocketAddress.Namespace.ABSTRACT));
            String b64 = Base64.getEncoder().encodeToString(jsonPayload.getBytes(StandardCharsets.UTF_8));
            String line = cmd + " " + b64 + "\n";
            OutputStream os = sock.getOutputStream();
            os.write(line.getBytes(StandardCharsets.UTF_8));
            os.flush();
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "sendCommand(" + cmd + ") failed: " + t);
            return false;
        } finally {
            if (sock != null) {
                try { sock.close(); } catch (Throwable ignored) {}
            }
        }
    }

    static String newReqId() {
        return System.currentTimeMillis() + "_" + (int) (Math.random() * 900000 + 100000);
    }

    static String sanitizeName(String raw, String fallback) {
        if (raw == null || raw.trim().isEmpty()) {
            return fallback;
        }
        String s = raw.trim();
        int slash = Math.max(s.lastIndexOf('/'), s.lastIndexOf('\\'));
        if (slash >= 0 && slash + 1 < s.length()) {
            s = s.substring(slash + 1);
        }
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?'
                    || c == '"' || c == '<' || c == '>' || c == '|') {
                sb.append('_');
            } else {
                sb.append(c);
            }
        }
        String out = sb.toString().trim();
        while (out.startsWith(".")) {
            out = out.substring(1);
        }
        if (out.isEmpty() || "..".equals(out)) {
            return fallback;
        }
        if (out.length() > 140) {
            int dot = out.lastIndexOf('.');
            String ext = (dot > 0 && out.length() - dot <= 12) ? out.substring(dot) : "";
            out = out.substring(0, 140 - ext.length()) + ext;
        }
        return out;
    }

    static String extForMime(String mime) {
        if (mime == null) return "";
        String m = mime.toLowerCase(Locale.US).trim();
        if ("image/jpeg".equals(m) || "image/jpg".equals(m)) return ".jpg";
        if ("image/png".equals(m)) return ".png";
        if ("image/webp".equals(m)) return ".webp";
        if ("image/gif".equals(m)) return ".gif";
        if ("image/heic".equals(m)) return ".heic";
        if ("video/mp4".equals(m)) return ".mp4";
        if ("video/webm".equals(m)) return ".webm";
        if ("video/quicktime".equals(m)) return ".mov";
        if ("audio/mpeg".equals(m)) return ".mp3";
        if ("audio/mp4".equals(m)) return ".m4a";
        if ("audio/wav".equals(m) || "audio/x-wav".equals(m)) return ".wav";
        if ("application/pdf".equals(m)) return ".pdf";
        if ("application/zip".equals(m)) return ".zip";
        if ("application/vnd.android.package-archive".equals(m)) return ".apk";
        if ("text/plain".equals(m)) return ".txt";
        if ("text/html".equals(m)) return ".html";
        if ("application/json".equals(m)) return ".json";
        if ("text/csv".equals(m)) return ".csv";
        return "";
    }

    static String guessMimeFromName(String name) {
        if (name == null) return "application/octet-stream";
        int dot = name.lastIndexOf('.');
        if (dot < 0 || dot + 1 >= name.length()) return "application/octet-stream";
        String ext = name.substring(dot + 1).toLowerCase(Locale.US);
        if ("jpg".equals(ext) || "jpeg".equals(ext)) return "image/jpeg";
        if ("png".equals(ext)) return "image/png";
        if ("webp".equals(ext)) return "image/webp";
        if ("gif".equals(ext)) return "image/gif";
        if ("heic".equals(ext) || "heif".equals(ext)) return "image/heic";
        if ("bmp".equals(ext)) return "image/bmp";
        if ("mp4".equals(ext) || "m4v".equals(ext)) return "video/mp4";
        if ("mkv".equals(ext)) return "video/x-matroska";
        if ("mov".equals(ext)) return "video/quicktime";
        if ("webm".equals(ext)) return "video/webm";
        if ("mp3".equals(ext)) return "audio/mpeg";
        if ("m4a".equals(ext)) return "audio/mp4";
        if ("wav".equals(ext)) return "audio/wav";
        if ("ogg".equals(ext)) return "audio/ogg";
        if ("flac".equals(ext)) return "audio/flac";
        if ("pdf".equals(ext)) return "application/pdf";
        if ("txt".equals(ext) || "log".equals(ext) || "md".equals(ext)) return "text/plain";
        if ("html".equals(ext) || "htm".equals(ext)) return "text/html";
        if ("json".equals(ext)) return "application/json";
        if ("csv".equals(ext)) return "text/csv";
        if ("xml".equals(ext)) return "application/xml";
        if ("zip".equals(ext)) return "application/zip";
        if ("apk".equals(ext)) return "application/vnd.android.package-archive";
        if ("doc".equals(ext)) return "application/msword";
        if ("docx".equals(ext)) return "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
        if ("xls".equals(ext)) return "application/vnd.ms-excel";
        if ("xlsx".equals(ext)) return "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
        if ("ppt".equals(ext)) return "application/vnd.ms-powerpoint";
        if ("pptx".equals(ext)) return "application/vnd.openxmlformats-officedocument.presentationml.presentation";
        return "application/octet-stream";
    }

    static String guessDisplayName(ContentResolver cr, Uri uri, String fallbackMime, int idx) {
        String name = null;
        if (cr != null && uri != null) {
            Cursor c = null;
            try {
                c = cr.query(uri, new String[] { "_display_name" }, null, null, null);
                if (c != null && c.moveToFirst()) {
                    int col = c.getColumnIndex("_display_name");
                    if (col >= 0) {
                        name = c.getString(col);
                    }
                }
            } catch (Throwable ignored) {
            } finally {
                if (c != null) {
                    try { c.close(); } catch (Throwable ignored) {}
                }
            }
            if ((name == null || name.trim().isEmpty()) && uri.getLastPathSegment() != null) {
                name = uri.getLastPathSegment();
            }
        }
        String ext = extForMime(fallbackMime);
        String fallback = "shared_" + idx + (ext.isEmpty() ? ".bin" : ext);
        String clean = sanitizeName(name, fallback);
        if (clean.indexOf('.') < 0 && !ext.isEmpty()) {
            clean = clean + ext;
        }
        return clean;
    }

    static boolean copyUriToFile(ContentResolver cr, Uri uri, File dst) {
        if (cr == null || uri == null || dst == null) return false;
        InputStream in = null;
        FileOutputStream out = null;
        try {
            in = cr.openInputStream(uri);
            if (in == null) return false;
            File parent = dst.getParentFile();
            if (parent != null && !parent.exists()) {
                parent.mkdirs();
            }
            out = new FileOutputStream(dst);
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
            }
            out.flush();
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "copyUriToFile failed for " + uri + ": " + t);
            return false;
        } finally {
            if (in != null) {
                try { in.close(); } catch (Throwable ignored) {}
            }
            if (out != null) {
                try { out.close(); } catch (Throwable ignored) {}
            }
        }
    }

    static String jsonStr(String s) {
        if (s == null) return "\"\"";
        StringBuilder sb = new StringBuilder(s.length() + 4);
        sb.append('"');
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '"') sb.append("\\\"");
            else if (c == '\\') sb.append("\\\\");
            else if (c == '\n') sb.append("\\n");
            else if (c == '\r') sb.append("\\r");
            else if (c == '\t') sb.append("\\t");
            else if (c < 0x20) sb.append(String.format(Locale.US, "\\u%04x", (int) c));
            else sb.append(c);
        }
        sb.append('"');
        return sb.toString();
    }
}
