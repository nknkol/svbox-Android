package android.net;

import android.os.Parcelable;

public final class NetworkAgentConfig implements Parcelable {
    public static final class Builder {
        public Builder() {}
        public Builder setLegacyType(int legacyType) { return this; }
        public Builder setLegacyTypeName(String legacyTypeName) { return this; }
        public Builder setLegacyExtraInfo(String legacyExtraInfo) { return this; }
        public Builder setUnvalidatedConnectivityAcceptable(boolean acceptable) { return this; }
        public Builder setPartialConnectivityAcceptable(boolean acceptable) { return this; }
        public NetworkAgentConfig build() { return null; }
    }
}
