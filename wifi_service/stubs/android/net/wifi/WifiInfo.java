package android.net.wifi;

import android.net.TransportInfo;
import android.os.Parcelable;
import java.net.InetAddress;

public class WifiInfo implements TransportInfo, Parcelable {
    public WifiInfo() {}
    public WifiInfo(WifiInfo source) {}
    public void setSSID(WifiSsid wifiSsid) {}
    public void setBSSID(String BSSID) {}
    public void setMacAddress(String macAddress) {}
    public void setInetAddress(InetAddress address) {}
    public void setNetworkId(int id) {}
    public void setRssi(int rssi) {}
    public void setLinkSpeed(int linkSpeed) {}
    public void setTxLinkSpeedMbps(int txLinkSpeed) {}
    public void setRxLinkSpeedMbps(int rxLinkSpeed) {}
    public void setMaxSupportedTxLinkSpeedMbps(int maxTx) {}
    public void setMaxSupportedRxLinkSpeedMbps(int maxRx) {}
    public void setFrequency(int frequency) {}
    public void setWifiStandard(int wifiStandard) {}
    public void setSupplicantState(SupplicantState state) {}
    public void setCurrentSecurityType(int securityType) {}
    public void setScore(int score) {}
    public void setIsPrimary(boolean isPrimary) {}
    public void setTrusted(boolean trusted) {}
    public void setUsable(boolean usable) {}
    public void setHiddenSSID(boolean hidden) {}
    public void setMeteredHint(boolean meteredHint) {}
    public void setNetworkKey(String networkKey) {}
}
