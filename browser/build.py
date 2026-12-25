#!/usr/bin/env python3
"""Build & v2-sign browser/SvboxBrowser.apk (Android 14 WebView Browser with full Download support)."""
import hashlib
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
R8_JAR = os.path.join(REPO, "wm_agent", ".tools", "r8.jar")
KEY_DIR = os.path.join(REPO, "ime_bridge", ".tools")
BUILD_DIR = os.path.join(HERE, "build")
OUT_APK = os.path.join(HERE, "SvboxBrowser.apk")

ANDROID_NS = "http://schemas.android.com/apk/res/android"

# Android framework attribute resource IDs (verified against Android 14 framework)
ATTR_RES_IDS = {
    "theme": 0x01010000,
    "label": 0x01010001,
    "icon": 0x01010002,
    "name": 0x01010003,
    "exported": 0x01010010,
    "launchMode": 0x0101001d,
    "configChanges": 0x0101001f,
    "scheme": 0x01010027,
    "minSdkVersion": 0x0101020c,
    "versionCode": 0x0101021b,
    "versionName": 0x0101021c,
    "targetSdkVersion": 0x01010270,
    "hardwareAccelerated": 0x010102d3,
    "usesCleartextTraffic": 0x010104ec,
}

THEME_DEVICE_DEFAULT_LIGHT_NO_ACTION_BAR = 0x01030237

TYPE_REFERENCE = 0x01
TYPE_STRING = 0x03
TYPE_INT_DEC = 0x10
TYPE_INT_HEX = 0x11
TYPE_INT_BOOLEAN = 0x12

STUB_FILES = {
    "android/R.java": """package android;
public final class R {
    public static final class attr {
        public static final int progressBarStyleHorizontal = 0x01010078;
    }
}
""",
    "android/content/Context.java": """package android.content;
import android.content.res.Resources;
public class Context {
    public static final String DOWNLOAD_SERVICE = "download";
    public static final int RECEIVER_EXPORTED = 2;
    public Context getApplicationContext() { return this; }
    public Object getSystemService(String name) { return null; }
    public Resources getResources() { return null; }
    public void startActivity(Intent intent) {}
    public Intent registerReceiver(BroadcastReceiver r, IntentFilter f) { return null; }
    public Intent registerReceiver(BroadcastReceiver r, IntentFilter f, int flags) { return null; }
    public void unregisterReceiver(BroadcastReceiver r) {}
}
""",
    "android/content/res/Resources.java": """package android.content.res;
import android.util.DisplayMetrics;
public class Resources {
    public DisplayMetrics getDisplayMetrics() { return new DisplayMetrics(); }
}
""",
    "android/util/AttributeSet.java": """package android.util;
public interface AttributeSet {}
""",
    "android/util/DisplayMetrics.java": """package android.util;
public class DisplayMetrics {
    public float density = 2.0f;
}
""",
    "android/util/Log.java": """package android.util;
public final class Log {
    public static int i(String tag, String msg) { return 0; }
    public static int w(String tag, String msg) { return 0; }
    public static int e(String tag, String msg) { return 0; }
}
""",
    "android/util/Base64.java": """package android.util;
public class Base64 {
    public static final int DEFAULT = 0;
    public static byte[] decode(String str, int flags) { return new byte[0]; }
}
""",
    "android/net/Uri.java": """package android.net;
public class Uri {
    public static Uri parse(String s) { return new Uri(); }
    public static String encode(String s) { return s; }
}
""",
    "android/os/Bundle.java": """package android.os;
public class Bundle {}
""",
    "android/os/Looper.java": """package android.os;
public class Looper {
    public static Looper getMainLooper() { return new Looper(); }
}
""",
    "android/os/Handler.java": """package android.os;
public class Handler {
    public Handler(Looper l) {}
    public boolean post(Runnable r) { return true; }
}
""",
    "android/os/Environment.java": """package android.os;
import java.io.File;
public class Environment {
    public static String DIRECTORY_DOWNLOADS = "Download";
    public static File getExternalStoragePublicDirectory(String type) { return new File("/storage/emulated/0/" + type); }
}
""",
    "android/content/Intent.java": """package android.content;
import android.net.Uri;
public class Intent {
    public static final String ACTION_VIEW = "android.intent.action.VIEW";
    public static final String ACTION_GET_CONTENT = "android.intent.action.GET_CONTENT";
    public static final String CATEGORY_BROWSABLE = "android.intent.category.BROWSABLE";
    public Intent() {}
    public Intent(String action) {}
    public Intent(String action, Uri uri) {}
    public Intent addCategory(String cat) { return this; }
    public Intent setType(String type) { return this; }
    public String getType() { return null; }
    public String getAction() { return null; }
    public Uri getData() { return null; }
}
""",
    "android/content/IntentFilter.java": """package android.content;
public class IntentFilter {
    public IntentFilter(String action) {}
}
""",
    "android/content/BroadcastReceiver.java": """package android.content;
public abstract class BroadcastReceiver {
    public abstract void onReceive(Context context, Intent intent);
}
""",
    "android/app/Activity.java": """package android.app;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.view.View;
public class Activity extends Context {
    public static final int RESULT_OK = -1;
    protected void onCreate(Bundle savedInstanceState) {}
    protected void onNewIntent(Intent intent) {}
    protected void onDestroy() {}
    public void onBackPressed() {}
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {}
    public Intent getIntent() { return null; }
    public void setIntent(Intent i) {}
    public void setContentView(View view) {}
    public void startActivityForResult(Intent intent, int requestCode) {}
}
""",
    "android/app/DownloadManager.java": """package android.app;
import android.net.Uri;
public class DownloadManager {
    public static final String ACTION_DOWNLOAD_COMPLETE = "android.intent.action.DOWNLOAD_COMPLETE";
    public static final String ACTION_VIEW_DOWNLOADS = "android.intent.action.VIEW_DOWNLOADS";
    public long enqueue(Request request) { return 0L; }
    public static class Request {
        public static final int VISIBILITY_VISIBLE_NOTIFY_COMPLETED = 1;
        public Request(Uri uri) {}
        public Request setMimeType(String mimeType) { return this; }
        public Request addRequestHeader(String header, String value) { return this; }
        public Request setTitle(CharSequence title) { return this; }
        public Request setDescription(CharSequence desc) { return this; }
        public Request setNotificationVisibility(int v) { return this; }
        public Request setDestinationInExternalPublicDir(String dirType, String subPath) { return this; }
    }
}
""",
    "android/media/MediaScannerConnection.java": """package android.media;
import android.content.Context;
import android.net.Uri;
public class MediaScannerConnection {
    public interface OnScanCompletedListener {
        void onScanCompleted(String path, Uri uri);
    }
    public static void scanFile(Context ctx, String[] paths, String[] mimeTypes, OnScanCompletedListener cb) {}
}
""",
    "android/view/Gravity.java": """package android.view;
public class Gravity {
    public static final int CENTER_VERTICAL = 16;
}
""",
    "android/view/KeyEvent.java": """package android.view;
public class KeyEvent {
    public static final int KEYCODE_ENTER = 66;
    public static final int ACTION_DOWN = 0;
    public int getKeyCode() { return 0; }
    public int getAction() { return 0; }
}
""",
    "android/view/inputmethod/EditorInfo.java": """package android.view.inputmethod;
public class EditorInfo {
    public static final int IME_ACTION_GO = 2;
    public static final int IME_ACTION_SEARCH = 3;
}
""",
    "android/view/View.java": """package android.view;
import android.content.Context;
public class View {
    public static final int VISIBLE = 0;
    public static final int GONE = 8;
    public interface OnClickListener { void onClick(View v); }
    public View(Context c) {}
    public void setBackgroundColor(int color) {}
    public void setFitsSystemWindows(boolean b) {}
    public void setPadding(int l, int t, int r, int b) {}
    public void setVisibility(int v) {}
    public void setOnClickListener(OnClickListener l) {}
    public void setMinimumWidth(int w) {}
    public void setMinimumHeight(int h) {}
    public boolean hasFocus() { return false; }
}
""",
    "android/view/ViewGroup.java": """package android.view;
import android.content.Context;
public class ViewGroup extends View {
    public static class LayoutParams {
        public static final int MATCH_PARENT = -1;
        public static final int WRAP_CONTENT = -2;
        public LayoutParams(int w, int h) {}
    }
    public static class MarginLayoutParams extends LayoutParams {
        public MarginLayoutParams(int w, int h) { super(w, h); }
        public void setMargins(int l, int t, int r, int b) {}
    }
    public ViewGroup(Context c) { super(c); }
    public void addView(View v, LayoutParams lp) {}
}
""",
    "android/widget/LinearLayout.java": """package android.widget;
import android.content.Context;
import android.view.ViewGroup;
public class LinearLayout extends ViewGroup {
    public static final int HORIZONTAL = 0;
    public static final int VERTICAL = 1;
    public static class LayoutParams extends ViewGroup.MarginLayoutParams {
        public LayoutParams(int w, int h) { super(w, h); }
        public LayoutParams(int w, int h, float weight) { super(w, h); }
    }
    public LinearLayout(Context c) { super(c); }
    public void setOrientation(int o) {}
    public void setGravity(int g) {}
}
""",
    "android/widget/TextView.java": """package android.widget;
import android.content.Context;
import android.view.KeyEvent;
import android.view.View;
public class TextView extends View {
    public interface OnEditorActionListener {
        boolean onEditorAction(TextView v, int actionId, KeyEvent event);
    }
    public TextView(Context c) { super(c); }
    public void setText(CharSequence text) {}
    public CharSequence getText() { return ""; }
    public void setTextSize(float sz) {}
    public void setTextColor(int color) {}
    public void setHint(CharSequence hint) {}
    public void setHintTextColor(int color) {}
    public void setSingleLine(boolean b) {}
    public void setImeOptions(int opts) {}
    public void setMinWidth(int w) {}
    public void setMinHeight(int h) {}
    public void setOnEditorActionListener(OnEditorActionListener l) {}
}
""",
    "android/widget/Button.java": """package android.widget;
import android.content.Context;
public class Button extends TextView {
    public Button(Context c) { super(c); }
}
""",
    "android/widget/EditText.java": """package android.widget;
import android.content.Context;
public class EditText extends TextView {
    public EditText(Context c) { super(c); }
}
""",
    "android/widget/ProgressBar.java": """package android.widget;
import android.content.Context;
import android.util.AttributeSet;
import android.view.View;
public class ProgressBar extends View {
    public ProgressBar(Context c, AttributeSet attrs, int defStyleAttr) { super(c); }
    public void setMax(int max) {}
    public void setProgress(int p) {}
}
""",
    "android/widget/Toast.java": """package android.widget;
import android.content.Context;
public class Toast {
    public static final int LENGTH_SHORT = 0;
    public static Toast makeText(Context ctx, CharSequence text, int duration) { return new Toast(); }
    public void show() {}
}
""",
    "android/webkit/ValueCallback.java": """package android.webkit;
public interface ValueCallback<T> {
    void onReceiveValue(T value);
}
""",
    "android/webkit/DownloadListener.java": """package android.webkit;
public interface DownloadListener {
    void onDownloadStart(String url, String userAgent, String contentDisposition, String mimetype, long contentLength);
}
""",
    "android/webkit/JavascriptInterface.java": """package android.webkit;
import java.lang.annotation.Retention;
import java.lang.annotation.RetentionPolicy;
@Retention(RetentionPolicy.RUNTIME)
public @interface JavascriptInterface {}
""",
    "android/webkit/CookieManager.java": """package android.webkit;
public class CookieManager {
    public static CookieManager getInstance() { return new CookieManager(); }
    public void setAcceptCookie(boolean accept) {}
    public void setAcceptThirdPartyCookies(WebView wv, boolean accept) {}
    public String getCookie(String url) { return null; }
}
""",
    "android/webkit/MimeTypeMap.java": """package android.webkit;
public class MimeTypeMap {
    public static MimeTypeMap getSingleton() { return new MimeTypeMap(); }
    public String getExtensionFromMimeType(String mimeType) { return null; }
}
""",
    "android/webkit/URLUtil.java": """package android.webkit;
public final class URLUtil {
    public static String guessFileName(String url, String contentDisposition, String mimeType) { return "download.bin"; }
}
""",
    "android/webkit/WebSettings.java": """package android.webkit;
public class WebSettings {
    public static final int MIXED_CONTENT_COMPATIBILITY_MODE = 2;
    public void setJavaScriptEnabled(boolean b) {}
    public void setDomStorageEnabled(boolean b) {}
    public void setDatabaseEnabled(boolean b) {}
    public void setUseWideViewPort(boolean b) {}
    public void setLoadWithOverviewMode(boolean b) {}
    public void setSupportZoom(boolean b) {}
    public void setBuiltInZoomControls(boolean b) {}
    public void setDisplayZoomControls(boolean b) {}
    public void setAllowFileAccess(boolean b) {}
    public void setAllowContentAccess(boolean b) {}
    public void setJavaScriptCanOpenWindowsAutomatically(boolean b) {}
    public void setMixedContentMode(int mode) {}
    public String getUserAgentString() { return ""; }
}
""",
    "android/webkit/WebViewClient.java": """package android.webkit;
public class WebViewClient {
    public boolean shouldOverrideUrlLoading(WebView view, String url) { return false; }
    public void onPageFinished(WebView view, String url) {}
}
""",
    "android/webkit/WebChromeClient.java": """package android.webkit;
import android.content.Intent;
import android.net.Uri;
public class WebChromeClient {
    public static abstract class FileChooserParams {
        public abstract Intent createIntent();
    }
    public void onProgressChanged(WebView view, int newProgress) {}
    public boolean onShowFileChooser(WebView wv, ValueCallback<Uri[]> cb, FileChooserParams params) { return false; }
}
""",
    "android/webkit/WebView.java": """package android.webkit;
import android.content.Context;
import android.view.ViewGroup;
public class WebView extends ViewGroup {
    public WebView(Context c) { super(c); }
    public WebSettings getSettings() { return new WebSettings(); }
    public void setWebViewClient(WebViewClient c) {}
    public void setWebChromeClient(WebChromeClient c) {}
    public void setDownloadListener(DownloadListener l) {}
    public void addJavascriptInterface(Object obj, String name) {}
    public void evaluateJavascript(String script, ValueCallback<String> cb) {}
    public void loadUrl(String url) {}
    public boolean canGoBack() { return false; }
    public void goBack() {}
    public boolean canGoForward() { return false; }
    public void goForward() {}
    public void reload() {}
    public void destroy() {}
}
""",
}


def run(cmd, **kw):
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True, **kw)


def make_globe_icon_png(size=96) -> bytes:
    """Generate a crisp 96x96 rounded blue globe launcher icon PNG with zero external deps."""
    cx = (size - 1) / 2.0
    cy = (size - 1) / 2.0
    r_bg = size * 0.46
    r_globe = size * 0.30
    raw = bytearray()
    for y in range(size):
        raw.append(0)
        for x in range(size):
            dx = x - cx
            dy = y - cy
            d = math.hypot(dx, dy)
            if d > r_bg + 1.0:
                raw.extend((0, 0, 0, 0))
                continue
            alpha = 255 if d <= r_bg else int(max(0.0, min(1.0, r_bg + 1.0 - d)) * 255)
            # Soft blue gradient background
            t = y / float(size)
            r = int(18 + 14 * t)
            g = int(124 + 42 * (1.0 - t))
            b = int(245 - 20 * t)
            # Draw white globe wireframe inside r_globe
            if d <= r_globe + 1.5:
                ring = abs(d - r_globe)
                eq = abs(dy)
                lat1 = abs(abs(dy) - r_globe * 0.48)
                mer1 = abs(dx)
                mer2 = abs(abs(dx) - math.sqrt(max(0.0, r_globe * r_globe - dy * dy)) * 0.52)
                line_dist = min(ring, eq, lat1, mer1, mer2)
                if d <= r_globe + 1.0 and line_dist < 2.2:
                    blend = max(0.0, min(1.0, (2.2 - line_dist) / 1.4))
                    r = int(r * (1 - blend) + 255 * blend)
                    g = int(g * (1 - blend) + 255 * blend)
                    b = int(b * (1 - blend) + 255 * blend)
            raw.extend((r, g, b, alpha))

    def chunk(ctype: bytes, data: bytes) -> bytes:
        c = ctype + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def build_string_pool(strings):
    offsets = []
    blob = bytearray()
    for s in strings:
        offsets.append(len(blob))
        u16 = s.encode("utf-16le")
        nchars = len(u16) // 2
        blob += struct.pack("<H", nchars) + u16 + b"\x00\x00"
    while len(blob) % 4 != 0:
        blob += b"\x00"
    header_size = 28
    strings_start = header_size + 4 * len(strings)
    chunk_size = strings_start + len(blob)
    hdr = struct.pack("<HHIIIIII", 0x0001, header_size, chunk_size, len(strings), 0, 0, strings_start, 0)
    off_table = b"".join(struct.pack("<I", o) for o in offsets)
    return hdr + off_table + bytes(blob)


def encode_axml(root_elem):
    res_attr_names = []
    other_strings = []

    def add_str(s):
        if s in res_attr_names:
            return
        if s not in other_strings:
            other_strings.append(s)

    def walk_collect(elem):
        tag, attrs, children = elem
        for ns, aname, vtype, val in attrs:
            if ns == ANDROID_NS and aname in ATTR_RES_IDS:
                if aname not in res_attr_names:
                    res_attr_names.append(aname)
        add_str(tag)
        for ns, aname, vtype, val in attrs:
            if ns is not None:
                add_str(ns)
            if not (ns == ANDROID_NS and aname in ATTR_RES_IDS):
                add_str(aname)
            if vtype == TYPE_STRING:
                add_str(str(val))
        for ch in children:
            walk_collect(ch)

    add_str("android")
    add_str(ANDROID_NS)
    walk_collect(root_elem)
    res_attr_names.sort(key=lambda n: ATTR_RES_IDS[n])
    strings = res_attr_names + [s for s in other_strings if s not in res_attr_names]
    str_idx = {s: i for i, s in enumerate(strings)}

    sp_chunk = build_string_pool(strings)
    res_ids = [ATTR_RES_IDS[n] for n in res_attr_names]
    rm_chunk = struct.pack("<HHI", 0x0180, 8, 8 + 4 * len(res_ids)) + b"".join(struct.pack("<I", rid) for rid in res_ids)

    line_no = [1]
    body = bytearray(struct.pack("<HHIIIII", 0x0100, 16, 24, line_no[0], 0xFFFFFFFF, str_idx["android"], str_idx[ANDROID_NS]))

    def emit_elem(elem):
        tag, attrs, children = elem
        line_no[0] += 1
        ln = line_no[0]
        sorted_attrs = sorted(
            attrs,
            key=lambda a: (0, ATTR_RES_IDS[a[1]]) if (a[0] == ANDROID_NS and a[1] in ATTR_RES_IDS) else (1, a[1]),
        )
        chunk_sz = 36 + 20 * len(sorted_attrs)
        body.extend(struct.pack("<HHIIIIIHHHHHH", 0x0102, 16, chunk_sz, ln, 0xFFFFFFFF, 0xFFFFFFFF, str_idx[tag], 20, 20, len(sorted_attrs), 0, 0, 0))
        for ns, aname, vtype, val in sorted_attrs:
            ns_i = str_idx[ns] if ns is not None else 0xFFFFFFFF
            name_i = str_idx[aname]
            if vtype == TYPE_STRING:
                s_i = str_idx[str(val)]
                raw_i = s_i
                data = s_i
            elif vtype == TYPE_INT_BOOLEAN:
                raw_i = 0xFFFFFFFF
                data = 0xFFFFFFFF if val else 0
            else:
                raw_i = 0xFFFFFFFF
                data = int(val) & 0xFFFFFFFF
            body.extend(struct.pack("<IIIHBBI", ns_i, name_i, raw_i, 8, 0, vtype, data))
        for ch in children:
            emit_elem(ch)
        line_no[0] += 1
        body.extend(struct.pack("<HHIIIII", 0x0103, 16, 24, line_no[0], 0xFFFFFFFF, 0xFFFFFFFF, str_idx[tag]))

    emit_elem(root_elem)
    line_no[0] += 1
    body.extend(struct.pack("<HHIIIII", 0x0101, 16, 24, line_no[0], 0xFFFFFFFF, str_idx["android"], str_idx[ANDROID_NS]))
    total = 8 + len(sp_chunk) + len(rm_chunk) + len(body)
    return struct.pack("<HHI", 0x0003, 8, total) + sp_chunk + rm_chunk + bytes(body)


def encode_resources_arsc(pkg_name="org.svbox.browser"):
    """Map 0x7f010000 (drawable/ic_launcher) -> 'res/drawable-mdpi/ic_launcher.png'."""
    global_pool = build_string_pool(["res/drawable-mdpi/ic_launcher.png"])
    type_pool = build_string_pool(["drawable"])
    key_pool = build_string_pool(["ic_launcher"])
    type_spec = struct.pack("<HHIBBHI", 0x0202, 16, 20, 1, 0, 0, 1) + struct.pack("<I", 0)
    cfg = struct.pack("<I", 64) + b"\x00" * 60
    offsets = struct.pack("<I", 0)
    entry = struct.pack("<HHIHBBI", 8, 0, 0, 8, 0, TYPE_STRING, 0)
    entries_start = 84 + len(offsets)
    type_chunk_sz = entries_start + len(entry)
    type_chunk = struct.pack("<HHIBBHII", 0x0201, 84, type_chunk_sz, 1, 0, 0, 1, entries_start) + cfg + offsets + entry

    pkg_u16 = pkg_name.encode("utf-16le")
    pkg_u16 = pkg_u16[:254] + b"\x00" * (256 - min(len(pkg_u16), 254))
    pkg_hdr_sz = 288
    type_strings_off = pkg_hdr_sz
    key_strings_off = pkg_hdr_sz + len(type_pool)
    pkg_total = pkg_hdr_sz + len(type_pool) + len(key_pool) + len(type_spec) + len(type_chunk)
    pkg_hdr = struct.pack("<HHII", 0x0200, pkg_hdr_sz, pkg_total, 0x7F) + pkg_u16 + struct.pack("<IIIII", type_strings_off, 1, key_strings_off, 1, 0)
    pkg_chunk = pkg_hdr + type_pool + key_pool + type_spec + type_chunk
    table_total = 12 + len(global_pool) + len(pkg_chunk)
    return struct.pack("<HHII", 0x0002, 12, table_total, 1) + global_pool + pkg_chunk


def len_prefixed(data: bytes) -> bytes:
    return struct.pack("<I", len(data)) + data


def compute_v2_chunked_sha256(sections):
    chunk_digests = []
    chunk_size = 1024 * 1024
    for sec in sections:
        off = 0
        n = len(sec)
        if n == 0:
            h = hashlib.sha256()
            h.update(b"\xa5" + struct.pack("<I", 0))
            chunk_digests.append(h.digest())
            continue
        while off < n:
            part = sec[off : off + chunk_size]
            h = hashlib.sha256()
            h.update(b"\xa5" + struct.pack("<I", len(part)))
            h.update(part)
            chunk_digests.append(h.digest())
            off += len(part)
    top = hashlib.sha256()
    top.update(b"\x5a" + struct.pack("<I", len(chunk_digests)))
    for d in chunk_digests:
        top.update(d)
    return top.digest()


def sign_apk_v2(apk_bytes: bytes, key_pem: str, cert_der_path: str, pub_der_path: str) -> bytes:
    eocd_off = apk_bytes.rfind(b"PK\x05\x06")
    cd_size, cd_offset = struct.unpack_from("<II", apk_bytes, eocd_off + 12)
    sec1 = apk_bytes[:cd_offset]
    sec3 = apk_bytes[cd_offset:eocd_off]
    sec4 = apk_bytes[eocd_off:]
    sig_alg_id = 0x0103
    digest = compute_v2_chunked_sha256([sec1, sec3, sec4])
    with open(cert_der_path, "rb") as f:
        cert_der = f.read()
    with open(pub_der_path, "rb") as f:
        pub_der = f.read()
    digest_entry = len_prefixed(struct.pack("<I", sig_alg_id) + len_prefixed(digest))
    signed_data = len_prefixed(digest_entry) + len_prefixed(len_prefixed(cert_der)) + len_prefixed(b"")
    openssl = shutil.which("openssl") or "/storage/Users/currentUser/.harmonybrew/bin/openssl"
    with tempfile.NamedTemporaryFile(delete=False) as tf:
        tf.write(signed_data)
        sd_path = tf.name
    try:
        sig_bytes = subprocess.check_output([openssl, "dgst", "-sha256", "-sign", key_pem, sd_path])
    finally:
        os.unlink(sd_path)
    sig_entry = len_prefixed(struct.pack("<I", sig_alg_id) + len_prefixed(sig_bytes))
    signer = len_prefixed(signed_data) + len_prefixed(sig_entry) + len_prefixed(pub_der)
    v2_value = len_prefixed(len_prefixed(signer))
    pairs = struct.pack("<QI", 4 + len(v2_value), 0x7109871A) + v2_value
    size_of_block = len(pairs) + 24
    total_block = 8 + size_of_block
    rem = (cd_offset + total_block) % 4096
    if rem != 0:
        pad_needed = 4096 - rem
        if pad_needed < 12:
            pad_needed += 4096
        pad_val = b"\x00" * (pad_needed - 12)
        pairs += struct.pack("<QI", 4 + len(pad_val), 0x42726577) + pad_val
        size_of_block = len(pairs) + 24
    sig_block = struct.pack("<Q", size_of_block) + pairs + struct.pack("<Q", size_of_block) + b"APK Sig Block 42"
    new_cd_offset = cd_offset + len(sig_block)
    new_eocd = sec4[:16] + struct.pack("<I", new_cd_offset) + sec4[20:]
    return sec1 + sig_block + sec3 + new_eocd


def build_aligned_zip(entries):
    buf = bytearray()
    cd_records = []
    for name, data, compress in entries:
        name_b = name.encode("utf-8")
        crc = zipfile.crc32(data) & 0xFFFFFFFF
        if compress:
            comp = zlib.compress(data, 9)[2:-4]
            method = 8
        else:
            comp = data
            method = 0
        local_off = len(buf)
        extra = b""
        if not compress:
            data_off = local_off + 30 + len(name_b)
            pad = (4 - (data_off % 4)) % 4
            if pad:
                extra = b"\x00" * pad
        buf += struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, 0, method, 0, 0, crc, len(comp), len(data), len(name_b), len(extra))
        buf += name_b + extra + comp
        cd_records.append(struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 20, 20, 0, method, 0, 0, crc, len(comp), len(data), len(name_b), 0, 0, 0, 0, 0, local_off) + name_b)
    cd_offset = len(buf)
    cd_blob = b"".join(cd_records)
    buf += cd_blob
    buf += struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(cd_records), len(cd_records), len(cd_blob), cd_offset, 0)
    return bytes(buf)


def build_dex() -> bytes:
    stubs_src = os.path.join(BUILD_DIR, "stubs_src")
    stubs_cls = os.path.join(BUILD_DIR, "stubs_classes")
    app_cls = os.path.join(BUILD_DIR, "classes")
    dex_out = os.path.join(BUILD_DIR, "dex")
    if os.path.exists(BUILD_DIR):
        shutil.rmtree(BUILD_DIR)
    os.makedirs(stubs_cls)
    os.makedirs(app_cls)
    os.makedirs(dex_out)

    stub_paths = []
    for rel, content in STUB_FILES.items():
        p = os.path.join(stubs_src, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(content)
        stub_paths.append(p)

    javac = shutil.which("javac") or "/storage/Users/currentUser/.harmonybrew/bin/javac"
    java = shutil.which("java") or "/storage/Users/currentUser/.harmonybrew/bin/java"
    run([javac, "-source", "8", "-target", "8", "-Xlint:-options", "-d", stubs_cls] + stub_paths)
    src_java = os.path.join(HERE, "src", "org", "svbox", "browser", "BrowserActivity.java")
    run([javac, "-source", "8", "-target", "8", "-Xlint:-options", "-cp", stubs_cls, "-d", app_cls, src_java])

    class_files = []
    for root, _, files in os.walk(app_cls):
        for fn in files:
            if fn.endswith(".class"):
                class_files.append(os.path.join(root, fn))
    run([java, "-cp", R8_JAR, "com.android.tools.r8.D8", "--min-api", "29", "--output", dex_out] + class_files)
    with open(os.path.join(dex_out, "classes.dex"), "rb") as f:
        return f.read()


def main():
    dex_bytes = build_dex()
    icon_png = make_globe_icon_png(96)
    manifest_tree = (
        "manifest",
        [
            (None, "package", TYPE_STRING, "org.svbox.browser"),
            (ANDROID_NS, "versionCode", TYPE_INT_DEC, 1),
            (ANDROID_NS, "versionName", TYPE_STRING, "1.0"),
        ],
        [
            ("uses-sdk", [(ANDROID_NS, "minSdkVersion", TYPE_INT_DEC, 29), (ANDROID_NS, "targetSdkVersion", TYPE_INT_DEC, 34)], []),
            ("uses-permission", [(ANDROID_NS, "name", TYPE_STRING, "android.permission.INTERNET")], []),
            ("uses-permission", [(ANDROID_NS, "name", TYPE_STRING, "android.permission.ACCESS_NETWORK_STATE")], []),
            ("uses-permission", [(ANDROID_NS, "name", TYPE_STRING, "android.permission.WRITE_EXTERNAL_STORAGE")], []),
            ("uses-permission", [(ANDROID_NS, "name", TYPE_STRING, "android.permission.READ_EXTERNAL_STORAGE")], []),
            (
                "application",
                [
                    (ANDROID_NS, "label", TYPE_STRING, "浏览器"),
                    (ANDROID_NS, "icon", TYPE_REFERENCE, 0x7F010000),
                    (ANDROID_NS, "hardwareAccelerated", TYPE_INT_BOOLEAN, True),
                    (ANDROID_NS, "usesCleartextTraffic", TYPE_INT_BOOLEAN, True),
                    (ANDROID_NS, "theme", TYPE_REFERENCE, THEME_DEVICE_DEFAULT_LIGHT_NO_ACTION_BAR),
                ],
                [
                    (
                        "activity",
                        [
                            (ANDROID_NS, "name", TYPE_STRING, ".BrowserActivity"),
                            (ANDROID_NS, "label", TYPE_STRING, "浏览器"),
                            (ANDROID_NS, "exported", TYPE_INT_BOOLEAN, True),
                            (ANDROID_NS, "launchMode", TYPE_INT_DEC, 1),
                            (ANDROID_NS, "configChanges", TYPE_INT_HEX, 0x0DA0),
                        ],
                        [
                            (
                                "intent-filter",
                                [],
                                [
                                    ("action", [(ANDROID_NS, "name", TYPE_STRING, "android.intent.action.MAIN")], []),
                                    ("category", [(ANDROID_NS, "name", TYPE_STRING, "android.intent.category.LAUNCHER")], []),
                                ],
                            ),
                            (
                                "intent-filter",
                                [],
                                [
                                    ("action", [(ANDROID_NS, "name", TYPE_STRING, "android.intent.action.VIEW")], []),
                                    ("category", [(ANDROID_NS, "name", TYPE_STRING, "android.intent.category.DEFAULT")], []),
                                    ("category", [(ANDROID_NS, "name", TYPE_STRING, "android.intent.category.BROWSABLE")], []),
                                    ("data", [(ANDROID_NS, "scheme", TYPE_STRING, "http")], []),
                                    ("data", [(ANDROID_NS, "scheme", TYPE_STRING, "https")], []),
                                ],
                            ),
                        ],
                    ),
                ],
            ),
        ],
    )
    manifest_axml = encode_axml(manifest_tree)
    arsc_bytes = encode_resources_arsc("org.svbox.browser")
    unsigned_apk = build_aligned_zip([
        ("AndroidManifest.xml", manifest_axml, True),
        ("res/drawable-mdpi/ic_launcher.png", icon_png, False),
        ("resources.arsc", arsc_bytes, False),
        ("classes.dex", dex_bytes, True),
    ])
    signed_apk = sign_apk_v2(
        unsigned_apk,
        os.path.join(KEY_DIR, "svbox-ime.key.pem"),
        os.path.join(KEY_DIR, "svbox-ime.cert.der"),
        os.path.join(KEY_DIR, "svbox-ime.pub.der"),
    )
    with open(OUT_APK, "wb") as f:
        f.write(signed_apk)
    print(f"Built {OUT_APK} ({len(signed_apk)} bytes, APK Signature Scheme v2)")


if __name__ == "__main__":
    main()
