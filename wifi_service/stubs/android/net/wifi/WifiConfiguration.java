package android.net.wifi;

import android.os.Parcelable;
import java.util.BitSet;

public class WifiConfiguration implements Parcelable {
    public static class Status {
        public static final int CURRENT = 0;
        public static final int DISABLED = 1;
        public static final int ENABLED = 2;
    }
    public static final int SECURITY_TYPE_PSK = 2;
    public int networkId;
    public int status;
    public String SSID;
    public String BSSID;
    public BitSet allowedKeyManagement;
    public WifiConfiguration() {}
    public WifiConfiguration(WifiConfiguration source) {}
    public void setSecurityParams(int securityType) {}
}
