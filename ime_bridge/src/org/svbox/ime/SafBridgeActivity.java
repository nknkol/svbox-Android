/* SPDX-License-Identifier: MIT */
package org.svbox.ime;

import android.app.Activity;
import android.content.ClipData;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Transparent Android SAF / PhotoPicker hijack bridge that delegates
 * OPEN_DOCUMENT, GET_CONTENT, CREATE_DOCUMENT, and MediaStore.ACTION_PICK_IMAGES
 * directly to HarmonyOS DocumentViewPicker / PhotoViewPicker.
 */
public class SafBridgeActivity extends Activity {
    private static final String ACTION_PICK_IMAGES = "android.provider.action.PICK_IMAGES";
    private static final String EXTRA_PICK_IMAGES_MAX = "android.provider.extra.PICK_IMAGES_MAX";

    private Handler mainHandler;
    private volatile boolean cancelled = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        mainHandler = new Handler(Looper.getMainLooper());
        final Intent intent = getIntent();
        if (intent == null) {
            setResult(RESULT_CANCELED);
            finish();
            return;
        }

        final String action = intent.getAction() != null ? intent.getAction() : "";
        final String mime = intent.getType() != null ? intent.getType() : "*/*";

        if (Intent.ACTION_CREATE_DOCUMENT.equals(action)) {
            handleCreateDocument(intent, mime);
            return;
        }

        handleOpenOrPick(intent, action, mime);
    }

    @Override
    protected void onDestroy() {
        cancelled = true;
        super.onDestroy();
    }

    private void handleCreateDocument(Intent intent, String mime) {
        try {
            String reqId = BridgeIpc.newReqId();
            String rawTitle = intent.getStringExtra(Intent.EXTRA_TITLE);
            String ext = BridgeIpc.extForMime(mime);
            String fallback = "export_" + reqId + (ext.isEmpty() ? ".bin" : ext);
            String cleanName = BridgeIpc.sanitizeName(rawTitle, fallback);
            if (cleanName.indexOf('.') < 0 && !ext.isEmpty()) {
                cleanName = cleanName + ext;
            }
            String bucket = "save_" + reqId;
            File dir = new File(BridgeIpc.BRIDGE_ROOT, bucket);
            dir.mkdirs();
            File target = new File(dir, cleanName);
            target.createNewFile();

            Uri contentUri = Uri.parse("content://" + BridgeIpc.PROVIDER_AUTHORITY
                    + "/" + bucket + "/" + Uri.encode(cleanName));
            Intent result = new Intent();
            result.setData(contentUri);
            result.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            setResult(RESULT_OK, result);
            Log.i(BridgeIpc.TAG, "CREATE_DOCUMENT granted " + contentUri);
        } catch (Throwable t) {
            Log.e(BridgeIpc.TAG, "CREATE_DOCUMENT failed: " + t);
            setResult(RESULT_CANCELED);
        }
        finish();
    }

    private void handleOpenOrPick(Intent intent, String action, String mime) {
        final String reqId = BridgeIpc.newReqId();
        boolean multi = intent.getBooleanExtra(Intent.EXTRA_ALLOW_MULTIPLE, false);
        int maxCount = intent.getIntExtra(EXTRA_PICK_IMAGES_MAX, multi ? 9 : 1);
        if (maxCount > 1) {
            multi = true;
        }
        if (maxCount < 1) {
            maxCount = 1;
        }
        String effMime = mime;
        String[] extraMimes = intent.getStringArrayExtra(Intent.EXTRA_MIME_TYPES);
        if (extraMimes != null && extraMimes.length > 0 && ("*/*".equals(effMime) || effMime.isEmpty())) {
            effMime = extraMimes[0];
        }
        String lowMime = effMime.toLowerCase(Locale.US);
        String mode = (ACTION_PICK_IMAGES.equals(action)
                || lowMime.startsWith("image/")
                || lowMime.startsWith("video/")) ? "photo" : "open";

        final String payload = "{\"reqId\":" + BridgeIpc.jsonStr(reqId)
                + ",\"mode\":" + BridgeIpc.jsonStr(mode)
                + ",\"mime\":" + BridgeIpc.jsonStr(effMime)
                + ",\"multi\":" + (multi ? "true" : "false")
                + ",\"maxCount\":" + maxCount
                + "}";

        final String finalMode = mode;
        final boolean finalMulti = multi;
        Thread worker = new Thread(new Runnable() {
            @Override
            public void run() {
                if (!BridgeIpc.sendCommand("BRIDGE_PICK", payload)) {
                    finishCancelled();
                    return;
                }
                Log.i(BridgeIpc.TAG, "Waiting for HarmonyOS picker reqId=" + reqId + " mode=" + finalMode);
                File respFile = new File(BridgeIpc.BRIDGE_ROOT, "resp_" + reqId + ".txt");
                long deadline = System.currentTimeMillis() + 180000L;
                while (!cancelled && System.currentTimeMillis() < deadline) {
                    if (respFile.exists() && respFile.length() > 0) {
                        deliverResponse(reqId, respFile, finalMulti);
                        return;
                    }
                    try {
                        Thread.sleep(60);
                    } catch (InterruptedException ie) {
                        break;
                    }
                }
                finishCancelled();
            }
        }, "svbox-saf-wait");
        worker.setDaemon(true);
        worker.start();
    }

    private void deliverResponse(String reqId, File respFile, boolean allowMulti) {
        final List<Uri> pickedUris = new ArrayList<Uri>();
        String status = "CANCEL";
        BufferedReader br = null;
        try {
            br = new BufferedReader(new InputStreamReader(new FileInputStream(respFile), StandardCharsets.UTF_8));
            String first = br.readLine();
            if (first != null) {
                status = first.trim();
            }
            if ("OK".equals(status)) {
                String bucket = "in_" + reqId;
                String line;
                while ((line = br.readLine()) != null) {
                    String name = line.trim();
                    if (name.isEmpty()) continue;
                    File f = new File(new File(BridgeIpc.BRIDGE_ROOT, bucket), name);
                    if (f.exists()) {
                        Uri u = Uri.parse("content://" + BridgeIpc.PROVIDER_AUTHORITY
                                + "/" + bucket + "/" + Uri.encode(name));
                        pickedUris.add(u);
                    }
                }
            }
        } catch (Throwable t) {
            Log.e(BridgeIpc.TAG, "deliverResponse failed: " + t);
        } finally {
            if (br != null) {
                try { br.close(); } catch (Throwable ignored) {}
            }
            try { respFile.delete(); } catch (Throwable ignored) {}
        }

        if (!"OK".equals(status) || pickedUris.isEmpty()) {
            finishCancelled();
            return;
        }

        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                Intent result = new Intent();
                result.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
                if (pickedUris.size() == 1 && !allowMulti) {
                    result.setData(pickedUris.get(0));
                } else {
                    result.setData(pickedUris.get(0));
                    ClipData clip = new ClipData(
                            "HarmonyOS Files",
                            new String[] { "*/*" },
                            new ClipData.Item(pickedUris.get(0))
                    );
                    for (int i = 1; i < pickedUris.size(); i++) {
                        clip.addItem(new ClipData.Item(pickedUris.get(i)));
                    }
                    result.setClipData(clip);
                }
                setResult(RESULT_OK, result);
                finish();
            }
        });
    }

    private void finishCancelled() {
        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                setResult(RESULT_CANCELED);
                finish();
            }
        });
    }
}
