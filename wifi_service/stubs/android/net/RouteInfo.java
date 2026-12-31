package android.net;

import android.os.Parcelable;
import java.net.InetAddress;

public final class RouteInfo implements Parcelable {
    public RouteInfo(IpPrefix destination, InetAddress gateway, String iface) {}
}
