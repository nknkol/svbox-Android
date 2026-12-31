package android.net;

import android.os.Parcelable;

public class NetworkInfo implements Parcelable {
    public enum DetailedState {
        IDLE, SCANNING, CONNECTING, AUTHENTICATING, OBTAINING_IPADDR, CONNECTED,
        SUSPENDED, DISCONNECTING, DISCONNECTED, FAILED, BLOCKED, VERIFYING_POOR_LINK,
        CAPTIVE_PORTAL_CHECK
    }
    public NetworkInfo(int type, int subtype, String typeName, String subtypeName) {}
    public void setDetailedState(DetailedState detailedState, String reason, String extraInfo) {}
    public void setIsAvailable(boolean isAvailable) {}
}
