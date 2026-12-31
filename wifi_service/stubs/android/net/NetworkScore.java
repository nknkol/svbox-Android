package android.net;

import android.content.Context;
import android.os.Looper;
import android.os.Parcelable;

public final class NetworkScore implements Parcelable {
    public static final class Builder {
        public Builder() {}
        public Builder setLegacyInt(int score) { return this; }
        public Builder setTransportPrimary(boolean isPrimary) { return this; }
        public Builder setKeepConnectedReason(int reason) { return this; }
        public NetworkScore build() { return null; }
    }
}
