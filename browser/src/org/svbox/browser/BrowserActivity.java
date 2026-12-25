package org.svbox.browser;

import android.app.Activity;
import android.app.DownloadManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.util.Base64;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.webkit.CookieManager;
import android.webkit.DownloadListener;
import android.webkit.JavascriptInterface;
import android.webkit.MimeTypeMap;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLDecoder;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Lightweight Android 14 WebView Browser with full DownloadManager + direct fallback
 * + blob/data URL download support + file chooser support.
 */
public final class BrowserActivity extends Activity {
    private static final String TAG = "SvboxBrowser";
    private static final String DEFAULT_HOME = "https://www.bing.com/";
    private static final int REQ_FILE_CHOOSER = 1001;

    private WebView webView;
    private EditText urlInput;
    private ProgressBar progressBar;
    private ValueCallback<Uri[]> filePathCallback;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private BroadcastReceiver downloadReceiver;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        buildUi();
        registerDownloadReceiver();

        String initialUrl = extractUrlFromIntent(getIntent());
        if (initialUrl == null || initialUrl.isEmpty()) {
            initialUrl = DEFAULT_HOME;
        }
        loadAddress(initialUrl);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        String u = extractUrlFromIntent(intent);
        if (u != null && !u.isEmpty()) {
            loadAddress(u);
        }
    }

    @Override
    protected void onDestroy() {
        if (downloadReceiver != null) {
            try {
                unregisterReceiver(downloadReceiver);
            } catch (Throwable ignored) {
            }
            downloadReceiver = null;
        }
        if (webView != null) {
            try {
                webView.destroy();
            } catch (Throwable ignored) {
            }
        }
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        if (webView != null && webView.canGoBack()) {
            webView.goBack();
        } else {
            super.onBackPressed();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_FILE_CHOOSER && filePathCallback != null) {
            Uri[] results = null;
            if (resultCode == RESULT_OK && data != null) {
                Uri single = data.getData();
                if (single != null) {
                    results = new Uri[] { single };
                }
            }
            filePathCallback.onReceiveValue(results);
            filePathCallback = null;
        }
    }

    private int dp(int v) {
        float d = getResources().getDisplayMetrics().density;
        return Math.max(1, (int) (v * d + 0.5f));
    }

    private Button makeToolbarBtn(String label, View.OnClickListener listener) {
        Button b = new Button(this);
        b.setText(label);
        b.setTextSize(14f);
        b.setTextColor(0xFF1F2329);
        b.setBackgroundColor(0x00000000);
        b.setPadding(dp(8), dp(4), dp(8), dp(4));
        b.setMinWidth(dp(34));
        b.setMinimumWidth(dp(34));
        b.setMinHeight(dp(36));
        b.setMinimumHeight(dp(36));
        b.setOnClickListener(listener);
        return b;
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(0xFFFFFFFF);
        root.setFitsSystemWindows(true);

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackgroundColor(0xFFF3F5F8);
        bar.setPadding(dp(6), dp(6), dp(6), dp(6));

        Button backBtn = makeToolbarBtn("\u2190", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (webView.canGoBack()) webView.goBack();
            }
        });
        Button fwdBtn = makeToolbarBtn("\u2192", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (webView.canGoForward()) webView.goForward();
            }
        });
        Button reloadBtn = makeToolbarBtn("\u21bb", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                webView.reload();
            }
        });

        urlInput = new EditText(this);
        urlInput.setSingleLine(true);
        urlInput.setHint("输入网址或搜索内容");
        urlInput.setTextSize(14f);
        urlInput.setTextColor(0xFF1F2329);
        urlInput.setHintTextColor(0xFF8C929A);
        urlInput.setBackgroundColor(0xFFFFFFFF);
        urlInput.setPadding(dp(10), dp(6), dp(10), dp(6));
        urlInput.setImeOptions(EditorInfo.IME_ACTION_GO);
        urlInput.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override
            public boolean onEditorAction(TextView v, int actionId, KeyEvent event) {
                if (actionId == EditorInfo.IME_ACTION_GO || actionId == EditorInfo.IME_ACTION_SEARCH ||
                    (event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER && event.getAction() == KeyEvent.ACTION_DOWN)) {
                    loadAddress(urlInput.getText().toString());
                    return true;
                }
                return false;
            }
        });

        Button dlBtn = makeToolbarBtn("\u2b07", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                openDownloadsUi();
            }
        });

        bar.addView(backBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(38)));
        bar.addView(fwdBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(38)));
        bar.addView(reloadBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(38)));
        LinearLayout.LayoutParams urlLp = new LinearLayout.LayoutParams(0, dp(38), 1f);
        urlLp.setMargins(dp(4), 0, dp(4), 0);
        bar.addView(urlInput, urlLp);
        bar.addView(dlBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(38)));

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(100);
        progressBar.setVisibility(View.GONE);

        webView = new WebView(this);
        configureWebView(webView);

        root.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(progressBar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(3)));
        root.addView(webView, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
    }

    private void configureWebView(WebView wv) {
        WebSettings s = wv.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setDatabaseEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(true);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        s.setAllowFileAccess(true);
        s.setAllowContentAccess(true);
        s.setJavaScriptCanOpenWindowsAutomatically(true);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE);

        try {
            CookieManager cm = CookieManager.getInstance();
            cm.setAcceptCookie(true);
            cm.setAcceptThirdPartyCookies(wv, true);
        } catch (Throwable ignored) {
        }

        wv.addJavascriptInterface(new BlobDownloadBridge(), "SvboxDl");

        wv.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, String url) {
                if (url == null) return false;
                String low = url.toLowerCase(Locale.ROOT);
                if (low.startsWith("http://") || low.startsWith("https://") ||
                    low.startsWith("about:") || low.startsWith("javascript:")) {
                    return false;
                }
                if (low.startsWith("data:") || low.startsWith("blob:")) {
                    handleDownload(url, null, null, null);
                    return true;
                }
                try {
                    Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
                    i.addCategory(Intent.CATEGORY_BROWSABLE);
                    startActivity(i);
                    return true;
                } catch (Throwable t) {
                    return true;
                }
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                super.onPageFinished(view, url);
                if (url != null && urlInput != null && !urlInput.hasFocus()) {
                    urlInput.setText(url);
                }
            }
        });

        wv.setWebChromeClient(new WebChromeClient() {
            @Override
            public void onProgressChanged(WebView view, int newProgress) {
                if (progressBar == null) return;
                if (newProgress >= 100) {
                    progressBar.setVisibility(View.GONE);
                } else {
                    progressBar.setVisibility(View.VISIBLE);
                    progressBar.setProgress(newProgress);
                }
            }

            @Override
            public boolean onShowFileChooser(WebView webView, ValueCallback<Uri[]> callback,
                                             WebChromeClient.FileChooserParams params) {
                if (filePathCallback != null) {
                    filePathCallback.onReceiveValue(null);
                }
                filePathCallback = callback;
                try {
                    Intent i = (params != null) ? params.createIntent() : new Intent(Intent.ACTION_GET_CONTENT);
                    if (i.getType() == null) i.setType("*/*");
                    startActivityForResult(i, REQ_FILE_CHOOSER);
                    return true;
                } catch (Throwable t) {
                    filePathCallback = null;
                    return false;
                }
            }
        });

        wv.setDownloadListener(new DownloadListener() {
            @Override
            public void onDownloadStart(String url, String userAgent, String contentDisposition,
                                        String mimetype, long contentLength) {
                handleDownload(url, userAgent, contentDisposition, mimetype);
            }
        });
    }

    private void openDownloadsUi() {
        try {
            Intent i = new Intent(DownloadManager.ACTION_VIEW_DOWNLOADS);
            startActivity(i);
        } catch (Throwable t) {
            showToast("文件保存在系统「下载 (Download)」目录");
        }
    }

    private void registerDownloadReceiver() {
        downloadReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                if (intent == null || !DownloadManager.ACTION_DOWNLOAD_COMPLETE.equals(intent.getAction())) {
                    return;
                }
                showToast("下载完成，已保存至 Download 目录");
            }
        };
        try {
            IntentFilter f = new IntentFilter(DownloadManager.ACTION_DOWNLOAD_COMPLETE);
            registerReceiver(downloadReceiver, f, Context.RECEIVER_EXPORTED);
        } catch (Throwable t) {
            try {
                registerReceiver(downloadReceiver, new IntentFilter(DownloadManager.ACTION_DOWNLOAD_COMPLETE));
            } catch (Throwable ignored) {
            }
        }
    }

    private String extractUrlFromIntent(Intent intent) {
        if (intent == null) return null;
        Uri data = intent.getData();
        if (data != null) return data.toString();
        return null;
    }

    private void loadAddress(String raw) {
        if (raw == null) return;
        String s = raw.trim();
        if (s.isEmpty()) return;
        if (!s.contains("://") && !s.startsWith("about:") && !s.startsWith("javascript:")) {
            if (s.contains(".") && !s.contains(" ")) {
                s = "https://" + s;
            } else {
                s = "https://www.bing.com/search?q=" + Uri.encode(s);
            }
        }
        urlInput.setText(s);
        webView.loadUrl(s);
    }

    private void showToast(final String msg) {
        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                try {
                    Toast.makeText(BrowserActivity.this, msg, Toast.LENGTH_SHORT).show();
                } catch (Throwable ignored) {
                }
            }
        });
    }

    private static String sanitizeFileName(String raw) {
        if (raw == null) return "download.bin";
        String s = raw.trim().replace('\\', '_').replace('/', '_').replace(':', '_')
                .replace('*', '_').replace('?', '_').replace('"', '_')
                .replace('<', '_').replace('>', '_').replace('|', '_');
        while (s.startsWith(".")) s = s.substring(1);
        if (s.isEmpty()) return "download_" + System.currentTimeMillis() + ".bin";
        if (s.length() > 140) s = s.substring(0, 140);
        return s;
    }

    private static String extractFilename(String url, String contentDisposition, String mimeType) {
        if (contentDisposition != null && !contentDisposition.isEmpty()) {
            // RFC 5987: filename*=UTF-8''...
            Matcher mStar = Pattern.compile("filename\\*\\s*=\\s*(?:UTF-8|utf-8)?''([^;\\r\\n]+)").matcher(contentDisposition);
            if (mStar.find()) {
                try {
                    return sanitizeFileName(URLDecoder.decode(mStar.group(1).trim(), "UTF-8"));
                } catch (Throwable ignored) {
                }
            }
            Matcher mPlain = Pattern.compile("filename\\s*=\\s*\"?([^\";\\r\\n]+)\"?").matcher(contentDisposition);
            if (mPlain.find()) {
                try {
                    return sanitizeFileName(URLDecoder.decode(mPlain.group(1).trim(), "UTF-8"));
                } catch (Throwable ignored) {
                    return sanitizeFileName(mPlain.group(1).trim());
                }
            }
        }
        String guessed = null;
        try {
            guessed = URLUtil.guessFileName(url, contentDisposition, mimeType);
        } catch (Throwable ignored) {
        }
        if (guessed == null || guessed.isEmpty() || "downloadfile.bin".equals(guessed)) {
            String ext = "";
            if (mimeType != null && !mimeType.isEmpty()) {
                String e = MimeTypeMap.getSingleton().getExtensionFromMimeType(mimeType);
                if (e != null && !e.isEmpty()) ext = "." + e;
            }
            guessed = "download_" + System.currentTimeMillis() + ext;
        }
        return sanitizeFileName(guessed);
    }

    private void handleDownload(final String url, final String userAgent,
                                final String contentDisposition, final String mimeType) {
        if (url == null || url.isEmpty()) return;
        Log.i(TAG, "onDownloadStart url=" + url + " mime=" + mimeType + " cd=" + contentDisposition);

        if (url.startsWith("data:")) {
            saveDataUrl(url, extractFilename("download", contentDisposition, mimeType), mimeType);
            return;
        }
        if (url.startsWith("blob:")) {
            final String fname = extractFilename("download", contentDisposition, mimeType);
            final String safeUrl = url.replace("\\", "\\\\").replace("'", "\\'");
            final String safeName = fname.replace("\\", "\\\\").replace("'", "\\'");
            final String safeMime = (mimeType != null ? mimeType : "").replace("'", "");
            String js = "(function(){fetch('" + safeUrl + "').then(function(r){return r.blob();}).then(function(b){"
                    + "var fr=new FileReader();fr.onloadend=function(){SvboxDl.saveDataUrl(fr.result,'" + safeName + "','" + safeMime + "');};"
                    + "fr.readAsDataURL(b);}).catch(function(e){SvboxDl.onError(String(e));});})();";
            webView.evaluateJavascript(js, null);
            return;
        }

        final String fileName = extractFilename(url, contentDisposition, mimeType);
        final String cookies = CookieManager.getInstance().getCookie(url);
        final String ua = (userAgent != null && !userAgent.isEmpty())
                ? userAgent : webView.getSettings().getUserAgentString();

        // Primary: Android system DownloadManager
        try {
            DownloadManager dm = (DownloadManager) getSystemService(Context.DOWNLOAD_SERVICE);
            if (dm != null) {
                DownloadManager.Request req = new DownloadManager.Request(Uri.parse(url));
                if (mimeType != null && !mimeType.isEmpty()) {
                    req.setMimeType(mimeType);
                }
                if (cookies != null && !cookies.isEmpty()) {
                    req.addRequestHeader("Cookie", cookies);
                }
                if (ua != null && !ua.isEmpty()) {
                    req.addRequestHeader("User-Agent", ua);
                }
                req.setTitle(fileName);
                req.setDescription("正在下载 " + fileName);
                req.setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
                req.setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, fileName);
                dm.enqueue(req);
                showToast("开始下载：" + fileName);
                return;
            }
        } catch (Throwable dmErr) {
            Log.w(TAG, "DownloadManager enqueue failed, falling back to direct HTTP download: " + dmErr);
        }

        // Fallback: direct HTTP stream straight into /storage/emulated/0/Download
        showToast("开始下载：" + fileName);
        new Thread(new Runnable() {
            @Override
            public void run() {
                directHttpDownload(url, ua, cookies, fileName, mimeType);
            }
        }, "svbox-dl").start();
    }

    private File resolveUniqueDownloadFile(String fileName) {
        File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
        if (dir == null) {
            dir = new File("/storage/emulated/0/Download");
        }
        if (!dir.exists()) {
            dir.mkdirs();
        }
        File out = new File(dir, fileName);
        if (!out.exists()) return out;
        int dot = fileName.lastIndexOf('.');
        String stem = dot > 0 ? fileName.substring(0, dot) : fileName;
        String ext = dot > 0 ? fileName.substring(dot) : "";
        for (int i = 1; i <= 999; i++) {
            File cand = new File(dir, stem + " (" + i + ")" + ext);
            if (!cand.exists()) return cand;
        }
        return new File(dir, stem + "_" + System.currentTimeMillis() + ext);
    }

    private void notifyMediaScanned(File f, String mimeType) {
        try {
            f.setReadable(true, false);
            f.setWritable(true, false);
        } catch (Throwable ignored) {
        }
        try {
            MediaScannerConnection.scanFile(
                    getApplicationContext(),
                    new String[] { f.getAbsolutePath() },
                    (mimeType != null && !mimeType.isEmpty()) ? new String[] { mimeType } : null,
                    null);
        } catch (Throwable ignored) {
        }
    }

    private void directHttpDownload(String urlStr, String ua, String cookies, String fileName, String mimeType) {
        HttpURLConnection conn = null;
        InputStream in = null;
        FileOutputStream fos = null;
        try {
            String cur = urlStr;
            for (int hop = 0; hop < 8; hop++) {
                conn = (HttpURLConnection) new URL(cur).openConnection();
                conn.setInstanceFollowRedirects(true);
                conn.setConnectTimeout(20000);
                conn.setReadTimeout(60000);
                if (ua != null && !ua.isEmpty()) conn.setRequestProperty("User-Agent", ua);
                if (cookies != null && !cookies.isEmpty()) conn.setRequestProperty("Cookie", cookies);
                int code = conn.getResponseCode();
                if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                    String loc = conn.getHeaderField("Location");
                    conn.disconnect();
                    if (loc == null || loc.isEmpty()) break;
                    cur = new URL(new URL(cur), loc).toString();
                    continue;
                }
                if (code < 200 || code >= 300) {
                    showToast("下载失败 (HTTP " + code + ")");
                    return;
                }
                break;
            }
            if (conn == null) return;
            File out = resolveUniqueDownloadFile(fileName);
            in = conn.getInputStream();
            fos = new FileOutputStream(out);
            byte[] buf = new byte[32768];
            int n;
            while ((n = in.read(buf)) > 0) {
                fos.write(buf, 0, n);
            }
            fos.flush();
            fos.close();
            fos = null;
            notifyMediaScanned(out, mimeType);
            showToast("下载完成：" + out.getName() + "（Download 目录）");
        } catch (Throwable e) {
            Log.e(TAG, "directHttpDownload failed: " + e);
            showToast("下载失败：" + e.getMessage());
        } finally {
            try { if (fos != null) fos.close(); } catch (Throwable ignored) {}
            try { if (in != null) in.close(); } catch (Throwable ignored) {}
            if (conn != null) conn.disconnect();
        }
    }

    private void saveDataUrl(final String dataUrl, final String fileName, final String mimeType) {
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    int comma = dataUrl.indexOf(',');
                    if (comma < 0) return;
                    String meta = dataUrl.substring(0, comma);
                    String body = dataUrl.substring(comma + 1);
                    byte[] bytes = meta.contains(";base64")
                            ? Base64.decode(body, Base64.DEFAULT)
                            : URLDecoder.decode(body, "UTF-8").getBytes("UTF-8");
                    File out = resolveUniqueDownloadFile(sanitizeFileName(fileName));
                    FileOutputStream fos = new FileOutputStream(out);
                    try {
                        fos.write(bytes);
                        fos.flush();
                    } finally {
                        fos.close();
                    }
                    notifyMediaScanned(out, mimeType);
                    showToast("下载完成：" + out.getName() + "（Download 目录）");
                } catch (Throwable e) {
                    showToast("保存下载失败：" + e.getMessage());
                }
            }
        }, "svbox-dl-data").start();
    }

    private final class BlobDownloadBridge {
        @JavascriptInterface
        public void saveDataUrl(String dataUrl, String fileName, String mimeType) {
            BrowserActivity.this.saveDataUrl(dataUrl, fileName, mimeType);
        }

        @JavascriptInterface
        public void onError(String msg) {
            showToast("下载失败：" + msg);
        }
    }
}
