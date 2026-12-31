package android.os.connectivity;

import android.os.Parcelable;

public final class WifiActivityEnergyInfo implements Parcelable {
    public WifiActivityEnergyInfo(long timeSinceBootMillis, int stackState,
            long txDurationMillis, long rxDurationMillis, long scanDurationMillis,
            long idleDurationMillis) {}
}
