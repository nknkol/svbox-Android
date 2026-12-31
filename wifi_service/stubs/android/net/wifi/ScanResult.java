package android.net.wifi;

import android.os.Parcelable;

public final class ScanResult implements Parcelable {
    public String SSID;
    public String BSSID;
    public String capabilities;
    public int level;
    public int frequency;
    public long timestamp;
    public ScanResult() {}
    public void setWifiSsid(WifiSsid ssid) {}
    public void setWifiStandard(int standard) {}
}
