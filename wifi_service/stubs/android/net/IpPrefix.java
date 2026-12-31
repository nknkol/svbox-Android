package android.net;

import android.os.Parcelable;
import java.net.InetAddress;

public final class IpPrefix implements Parcelable {
    public IpPrefix(InetAddress address, int prefixLength) {}
    public IpPrefix(String prefix) {}
}
