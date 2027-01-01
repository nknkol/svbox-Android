/* SPDX-License-Identifier: MIT */
package com.android.server.wifi;

import android.content.Context;
import android.content.Intent;
import android.net.ConnectivityManager;
import android.net.DhcpInfo;
import android.net.IpPrefix;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkAgent;
import android.net.NetworkAgentConfig;
import android.net.NetworkCapabilities;
import android.net.NetworkInfo;
import android.net.NetworkProvider;
import android.net.NetworkScore;
import android.net.RouteInfo;
import android.net.wifi.IActionListener;
import android.net.wifi.IBooleanListener;
import android.net.wifi.IWifiManager;
import android.net.wifi.INetworkRequestMatchCallback;
import android.net.wifi.IOnWifiActivityEnergyInfoListener;
import android.net.wifi.IOnWifiDriverCountryCodeChangedListener;
import android.net.wifi.IScanResultsCallback;
import android.net.wifi.ISoftApCallback;
import android.net.wifi.IStringListener;
import android.net.wifi.ISubsystemRestartCallback;
import android.net.wifi.ITrafficStateCallback;
import android.net.wifi.IWifiNetworkStateChangedListener;
import android.net.wifi.ScanResult;
import android.net.wifi.SoftApConfiguration;
import android.net.wifi.SupplicantState;
import android.net.wifi.WifiConfiguration;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.net.wifi.WifiSsid;
import android.net.wifi.hotspot2.IProvisioningCallback;
import android.net.wifi.hotspot2.OsuProvider;
import android.net.wifi.hotspot2.PasspointConfiguration;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.SystemClock;
import android.os.SystemProperties;
import android.os.UserHandle;
import android.os.WorkSource;
import android.os.connectivity.WifiActivityEnergyInfo;
import android.util.Log;
import com.android.server.SystemService;
import com.android.wifi.x.com.android.modules.utils.ParceledListSlice;

import java.io.FileDescriptor;
import java.io.PrintWriter;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CopyOnWriteArrayList;

/**
 * Lightweight virtual Wi-Fi SystemService for SVBox Android 14 containers.
 *
 * Replaces the HAL-less stock service-wifi.jar inside system_server (zero changes to read-only
 * rootfs14/) so ConnectivityManager, WifiManager, Settings, SystemUI, AdbDebuggingManager
 * (Wireless Debugging), and third-party apps see a real connected TRANSPORT_WIFI network
 * backed by SVBox's bridged host network on wlan0.
 */
public final class WifiService extends SystemService {
    private static final String TAG = "SvboxWifiService";

    private HandlerThread mThread;
    private Handler mHandler;
    private SvboxWifiServiceImpl mImpl;

    public WifiService(Context context) {
        super(context);
    }

    @Override
    public void onStart() {
        mThread = new HandlerThread("SvboxWifiService");
        mThread.start();
        mHandler = new Handler(mThread.getLooper());
        mImpl = new SvboxWifiServiceImpl(getContext(), mThread, mHandler);
        Log.i(TAG, "Registering virtual wifi service");
        publishBinderService(Context.WIFI_SERVICE, mImpl);
    }

    @Override
    public void onBootPhase(int phase) {
        if (mImpl == null) return;
        if (phase == PHASE_THIRD_PARTY_APPS_CAN_START) {
            mImpl.scheduleConnect(0);
        } else if (phase == PHASE_BOOT_COMPLETED) {
            mImpl.onBootCompleted();
        }
    }

    private static final class SvboxWifiServiceImpl extends IWifiManager.Stub {
        private static final int NETWORK_ID = 1;
        private static final int RSSI = -45;
        private static final int LINK_SPEED_MBPS = 866;
        private static final int FREQ_MHZ = 5180;
        private static final int WIFI_STANDARD_11AX = 6;
        private static final long SUPPORTED_FEATURES =
                0x1L |          // WIFI_FEATURE_INFRA
                0x2L |          // WIFI_FEATURE_INFRA_5G
                0x8000000L |    // WIFI_FEATURE_WPA3_SAE
                0x20000000L;    // WIFI_FEATURE_OWE

        private final Context mContext;
        private final HandlerThread mThread;
        private final Handler mHandler;
        private final Object mLock = new Object();
        private final Set<Integer> mLoggedUnsupported =
                Collections.newSetFromMap(new ConcurrentHashMap<Integer, Boolean>());
        private final Map<Integer, String> mTxnNames = new HashMap<Integer, String>();
        private final Map<Integer, String> mTxnRetTypes = new HashMap<Integer, String>();
        private final CopyOnWriteArrayList<IScanResultsCallback> mScanCallbacks =
                new CopyOnWriteArrayList<IScanResultsCallback>();

        private volatile boolean mEnabled = true;
        private volatile int mWifiState = WifiManager.WIFI_STATE_ENABLED;
        private volatile boolean mBootCompleted = false;

        private String mSsid = "SVBox-WiFi";
        private String mQuotedSsid = "\"SVBox-WiFi\"";
        private String mBssid = "02:53:56:42:4f:58";
        private String mMac = "02:00:00:00:00:01";
        private String mIp = "192.168.100.15";
        private int mPrefix = 24;
        private String mGw = "192.168.100.1";
        private String mDns1 = "223.5.5.5";
        private String mDns2 = "8.8.8.8";

        private NetworkProvider mProvider;
        private boolean mProviderRegistered = false;
        private NetworkAgent mAgent;
        private volatile Network mCurrentNetwork;

        SvboxWifiServiceImpl(Context context, HandlerThread thread, Handler handler) {
            mContext = context;
            mThread = thread;
            mHandler = handler;
            loadConfigFromProps();
            introspectIfaceTransactions();
        }

        private void introspectIfaceTransactions() {
            try {
                Map<String, String> retByMethod = new HashMap<String, String>();
                for (Method m : IWifiManager.class.getDeclaredMethods()) {
                    retByMethod.put(m.getName(), m.getReturnType().getName());
                }
                for (Field f : IWifiManager.Stub.class.getDeclaredFields()) {
                    String fn = f.getName();
                    if (!fn.startsWith("TRANSACTION_")) continue;
                    f.setAccessible(true);
                    int code = f.getInt(null);
                    String mname = fn.substring("TRANSACTION_".length());
                    mTxnNames.put(Integer.valueOf(code), mname);
                    String rt = retByMethod.get(mname);
                    if (rt != null) mTxnRetTypes.put(Integer.valueOf(code), rt);
                }
            } catch (Throwable t) {
                Log.w(TAG, "IWifiManager reflection skipped: " + t);
            }
        }

        private void loadConfigFromProps() {
            String ssid = SystemProperties.get("svbox.wifi.ssid", "SVBox-WiFi");
            if (ssid != null && !ssid.isEmpty()) {
                mSsid = ssid;
                mQuotedSsid = "\"" + ssid + "\"";
            }
            String bssid = SystemProperties.get("svbox.wifi.bssid", "02:53:56:42:4f:58");
            if (bssid != null && bssid.length() == 17) mBssid = bssid.toLowerCase();
            String mac = SystemProperties.get("svbox.wifi.mac", "02:00:00:00:00:01");
            if (mac != null && mac.length() == 17) mMac = mac.toLowerCase();
            String ip = SystemProperties.get("svbox.wifi.ip", "192.168.100.15");
            if (ip != null && !ip.isEmpty()) mIp = ip;
            int pfx = SystemProperties.getInt("svbox.wifi.prefix", 24);
            mPrefix = (pfx >= 1 && pfx <= 32) ? pfx : 24;
            String gw = SystemProperties.get("svbox.wifi.gw", "192.168.100.1");
            if (gw != null && !gw.isEmpty()) mGw = gw;
            String dns1 = SystemProperties.get("svbox.wifi.dns1", "223.5.5.5");
            if (dns1 != null && !dns1.isEmpty()) mDns1 = dns1;
            String dns2 = SystemProperties.get("svbox.wifi.dns2", "8.8.8.8");
            if (dns2 != null && !dns2.isEmpty()) mDns2 = dns2;
        }

        void scheduleConnect(final int attempt) {
            mHandler.postDelayed(new Runnable() {
                @Override
                public void run() {
                    if (!mEnabled) return;
                    if (!connectNetworkAgentLocked()) {
                        if (attempt < 30) {
                            scheduleConnect(attempt + 1);
                        } else {
                            Log.e(TAG, "Failed to register virtual Wi-Fi NetworkAgent after 30 attempts");
                        }
                    }
                }
            }, attempt == 0 ? 150L : 500L);
        }

        void onBootCompleted() {
            mBootCompleted = true;
            mHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (!mEnabled) return;
                    if (mAgent == null) {
                        connectNetworkAgentLocked();
                    }
                    sendWifiBroadcasts(true);
                }
            });
        }

        private boolean connectNetworkAgentLocked() {
            synchronized (mLock) {
                if (!mEnabled) return true;
                if (mAgent != null) return true;
                try {
                    ConnectivityManager cm = (ConnectivityManager) mContext.getSystemService(
                            Context.CONNECTIVITY_SERVICE);
                    if (cm == null) return false;

                    if (mProvider == null) {
                        mProvider = new NetworkProvider(mContext, mThread.getLooper(), "SvboxWifiProvider");
                    }
                    if (!mProviderRegistered) {
                        cm.registerNetworkProvider(mProvider);
                        mProviderRegistered = true;
                    }

                    WifiInfo wifiInfo = buildWifiInfo(true);
                    LinkProperties lp = buildLinkProperties();
                    NetworkCapabilities nc = new NetworkCapabilities.Builder()
                            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_RESTRICTED)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_TRUSTED)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_ROAMING)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_CONGESTED)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_SUSPENDED)
                            .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VCN_MANAGED)
                            .setLinkDownstreamBandwidthKbps(LINK_SPEED_MBPS * 1000)
                            .setLinkUpstreamBandwidthKbps(LINK_SPEED_MBPS * 1000)
                            .setSignalStrength(RSSI)
                            .setSsid(mQuotedSsid)
                            .setTransportInfo(wifiInfo)
                            .build();

                    NetworkScore score = new NetworkScore.Builder()
                            .setLegacyInt(60)
                            .setTransportPrimary(true)
                            .setKeepConnectedReason(0)
                            .build();

                    NetworkAgentConfig cfg = new NetworkAgentConfig.Builder()
                            .setLegacyType(ConnectivityManager.TYPE_WIFI)
                            .setLegacyTypeName("WIFI")
                            .setLegacyExtraInfo(mQuotedSsid)
                            .setUnvalidatedConnectivityAcceptable(true)
                            .setPartialConnectivityAcceptable(true)
                            .build();

                    NetworkAgent agent = new NetworkAgent(
                            mContext, mThread.getLooper(), "SvboxWifiAgent",
                            nc, lp, score, cfg, mProvider) {
                        @Override
                        public void onNetworkUnwanted() {
                            Log.i(TAG, "onNetworkUnwanted ignored (virtual Wi-Fi remains active while enabled)");
                        }
                    };
                    Network net = agent.register();
                    agent.markConnected();
                    mAgent = agent;
                    mCurrentNetwork = net;
                    mWifiState = WifiManager.WIFI_STATE_ENABLED;
                    Log.i(TAG, "Virtual Wi-Fi connected: ssid=" + mSsid + " bssid=" + mBssid
                            + " ip=" + mIp + "/" + mPrefix + " gw=" + mGw + " net=" + net);
                    sendWifiBroadcasts(true);
                    return true;
                } catch (Throwable t) {
                    Log.w(TAG, "connectNetworkAgent attempt failed: " + t);
                    return false;
                }
            }
        }

        private void disconnectNetworkAgentLocked() {
            synchronized (mLock) {
                if (mAgent != null) {
                    try {
                        mAgent.unregister();
                    } catch (Throwable t) {
                        Log.w(TAG, "unregister agent warning: " + t);
                    }
                    mAgent = null;
                }
                mCurrentNetwork = null;
                mWifiState = WifiManager.WIFI_STATE_DISABLED;
                sendWifiBroadcasts(false);
            }
        }

        private void sendWifiBroadcasts(boolean connected) {
            long token = Binder.clearCallingIdentity();
            try {
                Intent stateIntent = new Intent(WifiManager.WIFI_STATE_CHANGED_ACTION);
                stateIntent.addFlags(Intent.FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT);
                stateIntent.putExtra(WifiManager.EXTRA_WIFI_STATE,
                        connected ? WifiManager.WIFI_STATE_ENABLED : WifiManager.WIFI_STATE_DISABLED);
                stateIntent.putExtra(WifiManager.EXTRA_PREVIOUS_WIFI_STATE,
                        connected ? WifiManager.WIFI_STATE_ENABLING : WifiManager.WIFI_STATE_ENABLED);
                mContext.sendStickyBroadcastAsUser(stateIntent, UserHandle.ALL);

                NetworkInfo ni = new NetworkInfo(ConnectivityManager.TYPE_WIFI, 0, "WIFI", "");
                ni.setIsAvailable(connected);
                ni.setDetailedState(
                        connected ? NetworkInfo.DetailedState.CONNECTED : NetworkInfo.DetailedState.DISCONNECTED,
                        null,
                        connected ? mQuotedSsid : null);
                Intent netIntent = new Intent(WifiManager.NETWORK_STATE_CHANGED_ACTION);
                netIntent.addFlags(Intent.FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT);
                netIntent.putExtra(WifiManager.EXTRA_NETWORK_INFO, ni);
                if (connected) {
                    netIntent.putExtra(WifiManager.EXTRA_BSSID, mBssid);
                    netIntent.putExtra(WifiManager.EXTRA_WIFI_INFO, buildWifiInfo(true));
                }
                mContext.sendStickyBroadcastAsUser(netIntent, UserHandle.ALL);

                if (connected) {
                    Intent scanIntent = new Intent(WifiManager.SCAN_RESULTS_AVAILABLE_ACTION);
                    scanIntent.addFlags(Intent.FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT);
                    scanIntent.putExtra(WifiManager.EXTRA_RESULTS_UPDATED, true);
                    mContext.sendBroadcastAsUser(scanIntent, UserHandle.ALL);
                }
            } catch (Throwable t) {
                if (mBootCompleted) {
                    Log.w(TAG, "sendWifiBroadcasts warning: " + t);
                }
            } finally {
                Binder.restoreCallingIdentity(token);
            }
        }

        private WifiInfo buildWifiInfo(boolean connected) {
            WifiInfo info = new WifiInfo();
            if (!connected) {
                info.setNetworkId(-1);
                info.setSupplicantState(SupplicantState.DISCONNECTED);
                return info;
            }
            info.setNetworkId(NETWORK_ID);
            info.setSSID(WifiSsid.fromUtf8Text(mSsid));
            info.setBSSID(mBssid);
            info.setMacAddress(mMac);
            info.setRssi(RSSI);
            info.setLinkSpeed(LINK_SPEED_MBPS);
            info.setTxLinkSpeedMbps(LINK_SPEED_MBPS);
            info.setRxLinkSpeedMbps(LINK_SPEED_MBPS);
            info.setMaxSupportedTxLinkSpeedMbps(LINK_SPEED_MBPS);
            info.setMaxSupportedRxLinkSpeedMbps(LINK_SPEED_MBPS);
            info.setFrequency(FREQ_MHZ);
            info.setWifiStandard(WIFI_STANDARD_11AX);
            info.setSupplicantState(SupplicantState.COMPLETED);
            info.setCurrentSecurityType(WifiConfiguration.SECURITY_TYPE_PSK);
            info.setScore(60);
            info.setIsPrimary(true);
            info.setTrusted(true);
            info.setUsable(true);
            info.setHiddenSSID(false);
            info.setMeteredHint(false);
            info.setNetworkKey(mQuotedSsid + mBssid);
            try {
                info.setInetAddress(InetAddress.getByName(mIp));
            } catch (Throwable ignored) {}
            return info;
        }

        private WifiConfiguration buildWifiConfig() {
            WifiConfiguration cfg = new WifiConfiguration();
            cfg.networkId = NETWORK_ID;
            cfg.SSID = mQuotedSsid;
            cfg.BSSID = mBssid;
            cfg.status = mEnabled ? WifiConfiguration.Status.CURRENT : WifiConfiguration.Status.ENABLED;
            try {
                cfg.setSecurityParams(WifiConfiguration.SECURITY_TYPE_PSK);
            } catch (Throwable ignored) {}
            return cfg;
        }

        private ScanResult buildScanResult() {
            ScanResult sr = new ScanResult();
            sr.SSID = mSsid;
            sr.BSSID = mBssid;
            sr.capabilities = "[WPA2-PSK-CCMP][RSN-PSK-CCMP][ESS]";
            sr.level = RSSI;
            sr.frequency = FREQ_MHZ;
            sr.timestamp = SystemClock.elapsedRealtimeNanos() / 1000L;
            try {
                sr.setWifiSsid(WifiSsid.fromUtf8Text(mSsid));
                sr.setWifiStandard(WIFI_STANDARD_11AX);
            } catch (Throwable ignored) {}
            return sr;
        }

        private LinkProperties buildLinkProperties() throws Exception {
            LinkProperties lp = new LinkProperties();
            lp.setInterfaceName("wlan0");
            InetAddress ipAddr = InetAddress.getByName(mIp);
            InetAddress gwAddr = InetAddress.getByName(mGw);
            lp.addLinkAddress(new LinkAddress(ipAddr, mPrefix));

            byte[] ipBytes = ipAddr.getAddress();
            byte[] subBytes = new byte[4];
            int mask = (mPrefix == 0) ? 0 : (0xffffffff << (32 - mPrefix));
            for (int i = 0; i < 4; i++) {
                int shift = 24 - (i * 8);
                subBytes[i] = (byte) ((ipBytes[i] & 0xff) & ((mask >>> shift) & 0xff));
            }
            InetAddress subnetAddr = InetAddress.getByAddress(subBytes);
            lp.addRoute(new RouteInfo(new IpPrefix(subnetAddr, mPrefix), null, "wlan0"));
            lp.addRoute(new RouteInfo(new IpPrefix("0.0.0.0/0"), gwAddr, "wlan0"));
            lp.addDnsServer(InetAddress.getByName(mDns1));
            lp.addDnsServer(InetAddress.getByName(mDns2));
            if (gwAddr instanceof Inet4Address) {
                lp.setDhcpServerAddress((Inet4Address) gwAddr);
            }
            lp.setMtu(1500);
            return lp;
        }

        private static int ipv4ToLittleEndianInt(String ip) {
            try {
                byte[] b = InetAddress.getByName(ip).getAddress();
                if (b.length == 4) {
                    return (b[0] & 0xff)
                            | ((b[1] & 0xff) << 8)
                            | ((b[2] & 0xff) << 16)
                            | ((b[3] & 0xff) << 24);
                }
            } catch (Throwable ignored) {}
            return 0;
        }

        private static int prefixToLittleEndianMask(int prefix) {
            int beMask = (prefix == 0) ? 0 : (0xffffffff << (32 - prefix));
            return ((beMask >>> 24) & 0xff)
                    | (((beMask >>> 16) & 0xff) << 8)
                    | (((beMask >>> 8) & 0xff) << 16)
                    | ((beMask & 0xff) << 24);
        }

        // ---- IWifiManager overrides ----

        @Override
        public long getSupportedFeatures() {
            return SUPPORTED_FEATURES;
        }

        @Override
        public int getWifiEnabledState() {
            return mWifiState;
        }

        @Override
        public boolean setWifiEnabled(String packageName, final boolean enable) {
            mEnabled = enable;
            mHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (enable) {
                        connectNetworkAgentLocked();
                    } else {
                        disconnectNetworkAgentLocked();
                    }
                }
            });
            return true;
        }

        @Override
        public WifiInfo getConnectionInfo(String callingPackage, String callingFeatureId) {
            return buildWifiInfo(mEnabled);
        }

        @Override
        public Network getCurrentNetwork() {
            return mEnabled ? mCurrentNetwork : null;
        }

        @Override
        public DhcpInfo getDhcpInfo(String packageName) {
            DhcpInfo di = new DhcpInfo();
            if (mEnabled) {
                di.ipAddress = ipv4ToLittleEndianInt(mIp);
                di.gateway = ipv4ToLittleEndianInt(mGw);
                di.netmask = prefixToLittleEndianMask(mPrefix);
                di.dns1 = ipv4ToLittleEndianInt(mDns1);
                di.dns2 = ipv4ToLittleEndianInt(mDns2);
                di.serverAddress = di.gateway;
                di.leaseDuration = 86400;
            }
            return di;
        }

        @Override
        public ParceledListSlice getConfiguredNetworks(String packageName, String featureId, boolean callerNetworksOnly) {
            if (callerNetworksOnly) {
                return ParceledListSlice.emptyList();
            }
            return new ParceledListSlice<WifiConfiguration>(Collections.singletonList(buildWifiConfig()));
        }

        @Override
        public ParceledListSlice getPrivilegedConfiguredNetworks(String packageName, String featureId, Bundle extras) {
            return new ParceledListSlice<WifiConfiguration>(Collections.singletonList(buildWifiConfig()));
        }

        @Override
        public WifiConfiguration getPrivilegedConnectedNetwork(String packageName, String featureId, Bundle extras) {
            return mEnabled ? buildWifiConfig() : null;
        }

        @Override
        public List<ScanResult> getScanResults(String callingPackage, String callingFeatureId) {
            if (!mEnabled) {
                return Collections.emptyList();
            }
            return Collections.singletonList(buildScanResult());
        }

        @Override
        public boolean startScan(String packageName, String featureId) {
            if (!mEnabled) return false;
            mHandler.post(new Runnable() {
                @Override
                public void run() {
                    long token = Binder.clearCallingIdentity();
                    try {
                        Intent scanIntent = new Intent(WifiManager.SCAN_RESULTS_AVAILABLE_ACTION);
                        scanIntent.addFlags(Intent.FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT);
                        scanIntent.putExtra(WifiManager.EXTRA_RESULTS_UPDATED, true);
                        mContext.sendBroadcastAsUser(scanIntent, UserHandle.ALL);
                    } catch (Throwable ignored) {
                    } finally {
                        Binder.restoreCallingIdentity(token);
                    }
                    for (IScanResultsCallback cb : mScanCallbacks) {
                        try {
                            cb.onScanResultsAvailable();
                        } catch (Throwable ignored) {
                            mScanCallbacks.remove(cb);
                        }
                    }
                }
            });
            return true;
        }

        @Override
        public int calculateSignalLevel(int rssi) {
            if (rssi >= -55) return 4;
            if (rssi >= -66) return 3;
            if (rssi >= -77) return 2;
            if (rssi >= -88) return 1;
            return 0;
        }

        @Override
        public String getCountryCode(String packageName, String featureId) {
            return "CN";
        }

        @Override
        public String[] getFactoryMacAddresses() {
            return new String[] { mMac };
        }

        @Override
        public boolean is24GHzBandSupported() { return true; }

        @Override
        public boolean is5GHzBandSupported() { return true; }

        @Override
        public boolean is6GHzBandSupported() { return false; }

        @Override
        public boolean is60GHzBandSupported() { return false; }

        @Override
        public boolean isWifiStandardSupported(int standard) {
            return standard >= 1 && standard <= WIFI_STANDARD_11AX;
        }

        @Override
        public boolean isScanAlwaysAvailable() { return false; }

        @Override
        public void setScanAlwaysAvailable(boolean isAvailable, String packageName) {}

        @Override
        public boolean isScanThrottleEnabled() { return false; }

        @Override
        public void setScanThrottleEnabled(boolean enable) {}

        @Override
        public int getVerboseLoggingLevel() { return 0; }

        @Override
        public void enableVerboseLogging(int verbose) {}

        @Override
        public boolean isAutoWakeupEnabled() { return false; }

        @Override
        public void setAutoWakeupEnabled(boolean enable) {}

        @Override
        public boolean isCarrierNetworkOffloadEnabled(int subscriptionId, boolean merged) { return false; }

        @Override
        public void setCarrierNetworkOffloadEnabled(int subscriptionId, boolean merged, boolean enabled) {}

        @Override
        public boolean isWifiPasspointEnabled() { return false; }

        @Override
        public void setWifiPasspointEnabled(boolean enabled) {}

        @Override
        public int getWifiApEnabledState() { return WifiManager.WIFI_AP_STATE_DISABLED; }

        @Override
        public SoftApConfiguration getSoftApConfiguration() {
            return new SoftApConfiguration.Builder().build();
        }

        @Override
        public WifiConfiguration getWifiApConfiguration() {
            return new WifiConfiguration();
        }

        @Override
        public boolean setSoftApConfiguration(SoftApConfiguration softApConfig, String packageName) { return false; }

        @Override
        public boolean setWifiApConfiguration(WifiConfiguration wifiConfig, String packageName) { return false; }

        @Override
        public boolean acquireWifiLock(IBinder lock, int lockType, String tag, WorkSource ws) { return true; }

        @Override
        public void updateWifiLockWorkSource(IBinder lock, WorkSource ws) {}

        @Override
        public boolean releaseWifiLock(IBinder lock) { return true; }

        @Override
        public void initializeMulticastFiltering() {}

        @Override
        public boolean isMulticastEnabled() { return true; }

        @Override
        public void acquireMulticastLock(IBinder binder, String tag) {}

        @Override
        public void releaseMulticastLock(String tag) {}

        @Override
        public void connect(WifiConfiguration config, int netId, IActionListener listener, String packageName) {
            if (!mEnabled) setWifiEnabled(packageName, true);
            if (listener != null) {
                try { listener.onSuccess(); } catch (Throwable ignored) {}
            }
        }

        @Override
        public void save(WifiConfiguration config, IActionListener listener, String packageName) {
            if (listener != null) {
                try { listener.onSuccess(); } catch (Throwable ignored) {}
            }
        }

        @Override
        public void forget(int netId, IActionListener listener) {
            if (listener != null) {
                try { listener.onFailure(0); } catch (Throwable ignored) {}
            }
        }

        @Override
        public boolean disconnect(String packageName) { return true; }

        @Override
        public boolean reconnect(String packageName) { return true; }

        @Override
        public boolean reassociate(String packageName) { return true; }

        @Override
        public boolean enableNetwork(int netId, boolean disableOthers, String packageName) { return true; }

        @Override
        public boolean disableNetwork(int netId, String packageName) { return true; }

        @Override
        public int addOrUpdateNetwork(WifiConfiguration config, String packageName, Bundle extras) { return NETWORK_ID; }

        @Override
        public WifiManager.AddNetworkResult addOrUpdateNetworkPrivileged(WifiConfiguration config, String packageName) {
            return new WifiManager.AddNetworkResult(0, NETWORK_ID);
        }

        @Override
        public boolean removeNetwork(int netId, String packageName) { return false; }

        @Override
        public void allowAutojoin(int netId, boolean choice) {}

        @Override
        public void allowAutojoinPasspoint(String fqdn, boolean enableAutoJoin) {}

        @Override
        public void disableEphemeralNetwork(String SSID, String packageName) {}

        @Override
        public void factoryReset(String packageName) {}

        @Override
        public void restartWifiSubsystem() {}

        @Override
        public List<PasspointConfiguration> getPasspointConfigurations(String packageName) {
            return Collections.emptyList();
        }

        @Override
        public boolean addOrUpdatePasspointConfiguration(PasspointConfiguration config, String packageName) { return false; }

        @Override
        public boolean removePasspointConfiguration(String fqdn, String packageName) { return false; }

        @Override
        public void setPasspointMeteredOverride(String fqdn, int meteredOverride) {}

        @Override
        public void setMacRandomizationSettingPasspointEnabled(String fqdn, boolean enable) {}

        @Override
        public Map getAllMatchingFqdnsForScanResults(List scanResults) { return Collections.emptyMap(); }

        @Override
        public Map getAllMatchingPasspointProfilesForScanResults(List scanResults) { return Collections.emptyMap(); }

        @Override
        public Map getMatchingOsuProviders(List scanResults) { return Collections.emptyMap(); }

        @Override
        public Map getMatchingPasspointConfigsForOsuProviders(List osuProviders) { return Collections.emptyMap(); }

        @Override
        public Map getMatchingScanResults(List wifiConfigs, List scanResults, String packageName, String featureId) {
            return Collections.emptyMap();
        }

        @Override
        public List getWifiConfigsForPasspointProfiles(List fqdnList) { return Collections.emptyList(); }

        @Override
        public List getWifiConfigForMatchedNetworkSuggestionsSharedWithUser(List scanResults) {
            return Collections.emptyList();
        }

        @Override
        public List getNetworkSuggestions(String packageName) { return Collections.emptyList(); }

        @Override
        public int addNetworkSuggestions(List networkSuggestions, String packageName, String featureId) { return 0; }

        @Override
        public int removeNetworkSuggestions(List networkSuggestions, String packageName, int action) { return 0; }

        @Override
        public List getUsableChannels(int band, int mode, int filter, String packageName, Bundle extras) {
            return Collections.emptyList();
        }

        @Override
        public void getWifiActivityEnergyInfoAsync(IOnWifiActivityEnergyInfoListener listener) {
            if (listener != null) {
                try {
                    WifiActivityEnergyInfo info = new WifiActivityEnergyInfo(
                            SystemClock.elapsedRealtime(), 0, 0L, 0L, 0L, 0L);
                    listener.onWifiActivityEnergyInfo(info);
                } catch (Throwable ignored) {}
            }
        }

        @Override
        public void queryLastConfiguredTetheredApPassphraseSinceBoot(IStringListener listener) {
            if (listener != null) {
                try { listener.onResult(""); } catch (Throwable ignored) {}
            }
        }

        @Override
        public void queryAutojoinGlobal(IBooleanListener listener) {
            if (listener != null) {
                try { listener.onResult(true); } catch (Throwable ignored) {}
            }
        }

        @Override
        public void registerScanResultsCallback(IScanResultsCallback callback) {
            if (callback != null) mScanCallbacks.addIfAbsent(callback);
        }

        @Override
        public void unregisterScanResultsCallback(IScanResultsCallback callback) {
            if (callback != null) mScanCallbacks.remove(callback);
        }

        @Override
        public void registerTrafficStateCallback(ITrafficStateCallback callback) {}

        @Override
        public void unregisterTrafficStateCallback(ITrafficStateCallback callback) {}

        @Override
        public void registerSoftApCallback(ISoftApCallback callback) {}

        @Override
        public void unregisterSoftApCallback(ISoftApCallback callback) {}

        @Override
        public void registerSubsystemRestartCallback(ISubsystemRestartCallback callback) {}

        @Override
        public void unregisterSubsystemRestartCallback(ISubsystemRestartCallback callback) {}

        @Override
        public void registerDriverCountryCodeChangedListener(IOnWifiDriverCountryCodeChangedListener listener,
                String packageName, String featureId) {}

        @Override
        public void unregisterDriverCountryCodeChangedListener(IOnWifiDriverCountryCodeChangedListener listener) {}

        @Override
        public void registerNetworkRequestMatchCallback(INetworkRequestMatchCallback callback) {}

        @Override
        public void unregisterNetworkRequestMatchCallback(INetworkRequestMatchCallback callback) {}

        @Override
        public void addWifiNetworkStateChangedListener(IWifiNetworkStateChangedListener listener) {}

        @Override
        public void removeWifiNetworkStateChangedListener(IWifiNetworkStateChangedListener listener) {}

        @Override
        public void startRestrictingAutoJoinToSubscriptionId(int subscriptionId) {}

        @Override
        public void stopRestrictingAutoJoinToSubscriptionId() {}

        @Override
        public void startSubscriptionProvisioning(OsuProvider provider, IProvisioningCallback callback) {}

        @Override
        public boolean setWifiScoringEnabled(boolean enabled) { return true; }

        @Override
        public int getStaConcurrencyForMultiInternetMode() { return 0; }

        @Override
        public int getMaxNumberOfChannelsPerRequest() { return 16; }

        @Override
        public boolean isThirdPartyAppEnablingWifiConfirmationDialogEnabled() { return false; }

        @Override
        public void setThirdPartyAppEnablingWifiConfirmationDialogEnabled(boolean enable) {}

        @Override
        public boolean isDefaultCoexAlgorithmEnabled() { return false; }

        @Override
        public List getSsidsAllowlist(String packageName) { return Collections.emptyList(); }

        @Override
        public String[] getOemPrivilegedWifiAdminPackages() { return new String[0]; }

        public boolean isFeatureSupported(int feature) {
            return feature == 0 || feature == 1;
        }

        @Override
        public IInterface queryLocalInterface(String descriptor) {
            // Force in-process callers (e.g. BatteryExternalStatsWorker in system_server) through
            // onTransact() so new IWifiManager methods added in Android 15/16/17 are caught
            // gracefully instead of throwing uncaught AbstractMethodError.
            return null;
        }

        @Override
        public boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
            try {
                return super.onTransact(code, data, reply, flags);
            } catch (UnsupportedOperationException | AbstractMethodError | NoSuchMethodError e) {
                String mname = mTxnNames.get(Integer.valueOf(code));
                String rtype = mTxnRetTypes.get(Integer.valueOf(code));
                if (mLoggedUnsupported.add(Integer.valueOf(code))) {
                    Log.w(TAG, "Adapting unimplemented IWifiManager txn code=" + code +
                            " name=" + mname + " ret=" + rtype);
                }
                if (reply != null) {
                    reply.writeNoException();
                    if (rtype != null && rtype.endsWith("ParceledListSlice")) {
                        reply.writeInt(1);
                        if ("getScanResults".equals(mname)) {
                            new ParceledListSlice<ScanResult>(getScanResults("", null)).writeToParcel(reply, 1);
                        } else {
                            new ParceledListSlice<WifiConfiguration>(Collections.<WifiConfiguration>emptyList())
                                    .writeToParcel(reply, 1);
                        }
                    } else if ("java.util.List".equals(rtype) || "java.util.Map".equals(rtype) ||
                               "[Ljava.lang.String;".equals(rtype)) {
                        reply.writeInt(0);
                    } else {
                        reply.writeInt(0);
                        reply.writeInt(0);
                    }
                }
                return true;
            }
        }

        @Override
        protected void dump(FileDescriptor fd, PrintWriter pw, String[] args) {
            pw.println("SVBox Virtual WifiService");
            pw.println("  enabled=" + mEnabled + " state=" + mWifiState);
            pw.println("  ssid=" + mSsid + " bssid=" + mBssid + " mac=" + mMac);
            pw.println("  ip=" + mIp + "/" + mPrefix + " gw=" + mGw + " dns=" + mDns1 + "," + mDns2);
            pw.println("  network=" + mCurrentNetwork + " agent=" + (mAgent != null));
        }
    }
}
