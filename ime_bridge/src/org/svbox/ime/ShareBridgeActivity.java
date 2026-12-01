/* SPDX-License-Identifier: MIT */
package org.svbox.ime;

import android.app.Activity;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * Transparent Android ACTION_SEND / ACTION_SEND_MULTIPLE receiver that stages
 * shared files into /ipc/host_bridge and forwards them to HarmonyOS native ShareKit.
 */
public class ShareBridgeActivity extends Activity {
    private Handler mainHandler;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        mainHandler = new Handler(Looper.getMainLooper());
        final Intent intent = getIntent();
        if (intent == null) {
            finish();
            return;
        }

        final String action = intent.getAction();
        final String mime = intent.getType() != null ? intent.getType() : "*/*";
        final CharSequence textCs = intent.getCharSequenceExtra(Intent.EXTRA_TEXT);
        final String text = textCs != null ? textCs.toString() : "";
        final String subject = intent.getStringExtra(Intent.EXTRA_SUBJECT);
        final String title = subject != null ? subject : "";

        final List<Uri> uris = new ArrayList<Uri>();
        if (Intent.ACTION_SEND_MULTIPLE.equals(action)) {
            ArrayList<Uri> list = intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
            if (list != null) {
                for (int i = 0; i < list.size(); i++) {
                    Uri u = list.get(i);
                    if (u != null && !uris.contains(u)) uris.add(u);
                }
            }
        } else if (Intent.ACTION_SEND.equals(action)) {
            Uri single = intent.getParcelableExtra(Intent.EXTRA_STREAM);
            if (single != null) {
                uris.add(single);
            }
        }
        ClipData clip = intent.getClipData();
        if (clip != null) {
            int count = clip.getItemCount();
            for (int i = 0; i < count; i++) {
                ClipData.Item item = clip.getItemAt(i);
                if (item != null && item.getUri() != null && !uris.contains(item.getUri())) {
                    uris.add(item.getUri());
                }
            }
        }

        if (uris.isEmpty() && text.isEmpty()) {
            finish();
            return;
        }

        final ContentResolver cr = getContentResolver();
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    String reqId = BridgeIpc.newReqId();
                    String bucket = "share_" + reqId;
                    File dir = new File(BridgeIpc.BRIDGE_ROOT, bucket);
                    StringBuilder filesJson = new StringBuilder();
                    filesJson.append('[');
                    int staged = 0;
                    if (!uris.isEmpty()) {
                        dir.mkdirs();
                        for (int i = 0; i < uris.size(); i++) {
                            Uri u = uris.get(i);
                            String resolvedMime = mime;
                            try {
                                String cm = cr.getType(u);
                                if (cm != null && !cm.isEmpty() && !"*/*".equals(cm)) {
                                    resolvedMime = cm;
                                }
                            } catch (Throwable ignored) {}
                            String baseName = BridgeIpc.guessDisplayName(cr, u, resolvedMime, i);
                            File dst = new File(dir, baseName);
                            int dup = 1;
                            while (dst.exists()) {
                                int dot = baseName.lastIndexOf('.');
                                String stem = dot > 0 ? baseName.substring(0, dot) : baseName;
                                String ext = dot > 0 ? baseName.substring(dot) : "";
                                dst = new File(dir, stem + "_" + dup + ext);
                                dup++;
                            }
                            if (BridgeIpc.copyUriToFile(cr, u, dst)) {
                                if (staged > 0) filesJson.append(',');
                                String fMime = "*/*".equals(resolvedMime)
                                        ? BridgeIpc.guessMimeFromName(dst.getName())
                                        : resolvedMime;
                                filesJson.append("{\"rel\":")
                                        .append(BridgeIpc.jsonStr(bucket + "/" + dst.getName()))
                                        .append(",\"name\":").append(BridgeIpc.jsonStr(dst.getName()))
                                        .append(",\"mime\":").append(BridgeIpc.jsonStr(fMime))
                                        .append('}');
                                staged++;
                            }
                        }
                    }
                    filesJson.append(']');

                    if (staged > 0 || !text.isEmpty()) {
                        String payload = "{\"reqId\":" + BridgeIpc.jsonStr(reqId)
                                + ",\"mime\":" + BridgeIpc.jsonStr(mime)
                                + ",\"title\":" + BridgeIpc.jsonStr(title)
                                + ",\"text\":" + BridgeIpc.jsonStr(text)
                                + ",\"files\":" + filesJson.toString()
                                + "}";
                        BridgeIpc.sendCommand("BRIDGE_SHARE", payload);
                        Log.i(BridgeIpc.TAG, "Forwarded Android share reqId=" + reqId + " files=" + staged);
                    }
                } catch (Throwable err) {
                    Log.e(BridgeIpc.TAG, "ShareBridgeActivity failed: " + err);
                } finally {
                    mainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            finish();
                        }
                    });
                }
            }
        }, "svbox-share-tx");
        t.setDaemon(true);
        t.start();
    }
}
