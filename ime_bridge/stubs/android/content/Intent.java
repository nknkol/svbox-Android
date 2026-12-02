/* SPDX-License-Identifier: MIT */
package android.content;

import android.net.Uri;
import android.os.Parcelable;
import java.util.ArrayList;

public class Intent {
    public static final String ACTION_SEND = "android.intent.action.SEND";
    public static final String ACTION_SEND_MULTIPLE = "android.intent.action.SEND_MULTIPLE";
    public static final String ACTION_OPEN_DOCUMENT = "android.intent.action.OPEN_DOCUMENT";
    public static final String ACTION_GET_CONTENT = "android.intent.action.GET_CONTENT";
    public static final String ACTION_CREATE_DOCUMENT = "android.intent.action.CREATE_DOCUMENT";
    public static final String EXTRA_TEXT = "android.intent.extra.TEXT";
    public static final String EXTRA_SUBJECT = "android.intent.extra.SUBJECT";
    public static final String EXTRA_TITLE = "android.intent.extra.TITLE";
    public static final String EXTRA_STREAM = "android.intent.extra.STREAM";
    public static final String EXTRA_ALLOW_MULTIPLE = "android.intent.extra.ALLOW_MULTIPLE";
    public static final String EXTRA_MIME_TYPES = "android.intent.extra.MIME_TYPES";
    public static final int FLAG_GRANT_READ_URI_PERMISSION = 0x00000001;
    public static final int FLAG_GRANT_WRITE_URI_PERMISSION = 0x00000002;
    public static final int FLAG_GRANT_PERSISTABLE_URI_PERMISSION = 0x00000040;

    public Intent() {}
    public String getAction() { return null; }
    public String getType() { return null; }
    public String getStringExtra(String name) { return null; }
    public CharSequence getCharSequenceExtra(String name) { return null; }
    public boolean getBooleanExtra(String name, boolean defaultValue) { return defaultValue; }
    public int getIntExtra(String name, int defaultValue) { return defaultValue; }
    public String[] getStringArrayExtra(String name) { return null; }
    public <T extends Parcelable> T getParcelableExtra(String name) { return null; }
    public <T extends Parcelable> ArrayList<T> getParcelableArrayListExtra(String name) { return null; }
    public ClipData getClipData() { return null; }
    public Intent setData(Uri data) { return this; }
    public Intent setDataAndType(Uri data, String type) { return this; }
    public void setClipData(ClipData clip) {}
    public Intent addFlags(int flags) { return this; }
}
