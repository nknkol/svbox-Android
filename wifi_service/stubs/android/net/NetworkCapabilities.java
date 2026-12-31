package android.net;

import android.os.Parcelable;

public final class NetworkCapabilities implements Parcelable {
    public static final int TRANSPORT_WIFI = 1;
    public static final int NET_CAPABILITY_NOT_METERED = 11;
    public static final int NET_CAPABILITY_INTERNET = 12;
    public static final int NET_CAPABILITY_NOT_RESTRICTED = 13;
    public static final int NET_CAPABILITY_TRUSTED = 14;
    public static final int NET_CAPABILITY_NOT_VPN = 15;
    public static final int NET_CAPABILITY_NOT_ROAMING = 18;
    public static final int NET_CAPABILITY_NOT_CONGESTED = 20;
    public static final int NET_CAPABILITY_NOT_SUSPENDED = 21;
    public static final int NET_CAPABILITY_NOT_VCN_MANAGED = 28;

    public static final class Builder {
        public Builder() {}
        public Builder addTransportType(int transportType) { return this; }
        public Builder addCapability(int capability) { return this; }
        public Builder setLinkDownstreamBandwidthKbps(int downKbps) { return this; }
        public Builder setLinkUpstreamBandwidthKbps(int upKbps) { return this; }
        public Builder setSignalStrength(int signalStrength) { return this; }
        public Builder setSsid(String ssid) { return this; }
        public Builder setTransportInfo(TransportInfo transportInfo) { return this; }
        public NetworkCapabilities build() { return null; }
    }
}
