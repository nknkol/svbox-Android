package android.net;

import android.os.Parcelable;
import java.net.Inet4Address;
import java.net.InetAddress;

public final class LinkProperties implements Parcelable {
    public LinkProperties() {}
    public void setInterfaceName(String iface) {}
    public boolean addLinkAddress(LinkAddress address) { return true; }
    public boolean addRoute(RouteInfo route) { return true; }
    public boolean addDnsServer(InetAddress dnsServer) { return true; }
    public void setDhcpServerAddress(Inet4Address serverAddress) {}
    public void setMtu(int mtu) {}
}
