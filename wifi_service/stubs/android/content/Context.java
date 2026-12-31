package android.content;

import android.os.Parcelable;
import android.os.UserHandle;

public abstract class Context {
    public static final String WIFI_SERVICE = "wifi";
    public static final String WIFI_SCANNING_SERVICE = "wifiscanner";
    public static final String CONNECTIVITY_SERVICE = "connectivity";

    public abstract Object getSystemService(String name);
    public abstract void sendStickyBroadcastAsUser(Intent intent, UserHandle user);
    public abstract void sendBroadcastAsUser(Intent intent, UserHandle user);
}
