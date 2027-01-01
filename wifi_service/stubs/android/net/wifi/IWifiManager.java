package android.net.wifi;

import android.net.DhcpInfo;
import android.net.Network;
import android.net.wifi.hotspot2.IProvisioningCallback;
import android.net.wifi.hotspot2.OsuProvider;
import android.net.wifi.hotspot2.PasspointConfiguration;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.WorkSource;
import com.android.wifi.x.com.android.modules.utils.ParceledListSlice;
import java.util.List;
import java.util.Map;

public interface IWifiManager {
    public abstract static class Stub extends Binder implements IWifiManager {
        public long getSupportedFeatures() { return 0L; }
        public int getWifiEnabledState() { return 1; }
        public boolean setWifiEnabled(String packageName, boolean enable) { return false; }
        public WifiInfo getConnectionInfo(String callingPackage, String callingFeatureId) { return null; }
        public Network getCurrentNetwork() { return null; }
        public DhcpInfo getDhcpInfo(String packageName) { return null; }
        public ParceledListSlice getConfiguredNetworks(String packageName, String featureId, boolean callerNetworksOnly) { return null; }
        public ParceledListSlice getPrivilegedConfiguredNetworks(String packageName, String featureId, Bundle extras) { return null; }
        public WifiConfiguration getPrivilegedConnectedNetwork(String packageName, String featureId, Bundle extras) { return null; }
        public List<ScanResult> getScanResults(String callingPackage, String callingFeatureId) { return null; }
        public boolean startScan(String packageName, String featureId) { return false; }
        public int calculateSignalLevel(int rssi) { return 0; }
        public String getCountryCode(String packageName, String featureId) { return null; }
        public String[] getFactoryMacAddresses() { return null; }
        public boolean is24GHzBandSupported() { return false; }
        public boolean is5GHzBandSupported() { return false; }
        public boolean is6GHzBandSupported() { return false; }
        public boolean is60GHzBandSupported() { return false; }
        public boolean isWifiStandardSupported(int standard) { return false; }
        public boolean isScanAlwaysAvailable() { return false; }
        public void setScanAlwaysAvailable(boolean isAvailable, String packageName) {}
        public boolean isScanThrottleEnabled() { return false; }
        public void setScanThrottleEnabled(boolean enable) {}
        public int getVerboseLoggingLevel() { return 0; }
        public void enableVerboseLogging(int verbose) {}
        public boolean isAutoWakeupEnabled() { return false; }
        public void setAutoWakeupEnabled(boolean enable) {}
        public boolean isCarrierNetworkOffloadEnabled(int subscriptionId, boolean merged) { return false; }
        public void setCarrierNetworkOffloadEnabled(int subscriptionId, boolean merged, boolean enabled) {}
        public boolean isWifiPasspointEnabled() { return false; }
        public void setWifiPasspointEnabled(boolean enabled) {}
        public int getWifiApEnabledState() { return 11; }
        public SoftApConfiguration getSoftApConfiguration() { return null; }
        public WifiConfiguration getWifiApConfiguration() { return null; }
        public boolean setSoftApConfiguration(SoftApConfiguration softApConfig, String packageName) { return false; }
        public boolean setWifiApConfiguration(WifiConfiguration wifiConfig, String packageName) { return false; }
        public boolean acquireWifiLock(IBinder lock, int lockType, String tag, WorkSource ws) { return false; }
        public void updateWifiLockWorkSource(IBinder lock, WorkSource ws) {}
        public boolean releaseWifiLock(IBinder lock) { return false; }
        public void initializeMulticastFiltering() {}
        public boolean isMulticastEnabled() { return false; }
        public void acquireMulticastLock(IBinder binder, String tag) {}
        public void releaseMulticastLock(String tag) {}
        public void connect(WifiConfiguration config, int netId, IActionListener listener, String packageName) {}
        public void save(WifiConfiguration config, IActionListener listener, String packageName) {}
        public void forget(int netId, IActionListener listener) {}
        public boolean disconnect(String packageName) { return false; }
        public boolean reconnect(String packageName) { return false; }
        public boolean reassociate(String packageName) { return false; }
        public boolean enableNetwork(int netId, boolean disableOthers, String packageName) { return false; }
        public boolean disableNetwork(int netId, String packageName) { return false; }
        public int addOrUpdateNetwork(WifiConfiguration config, String packageName, Bundle extras) { return -1; }
        public WifiManager.AddNetworkResult addOrUpdateNetworkPrivileged(WifiConfiguration config, String packageName) { return null; }
        public boolean removeNetwork(int netId, String packageName) { return false; }
        public void allowAutojoin(int netId, boolean choice) {}
        public void allowAutojoinPasspoint(String fqdn, boolean enableAutoJoin) {}
        public void disableEphemeralNetwork(String SSID, String packageName) {}
        public void factoryReset(String packageName) {}
        public void restartWifiSubsystem() {}
        public List<PasspointConfiguration> getPasspointConfigurations(String packageName) { return null; }
        public boolean addOrUpdatePasspointConfiguration(PasspointConfiguration config, String packageName) { return false; }
        public boolean removePasspointConfiguration(String fqdn, String packageName) { return false; }
        public void setPasspointMeteredOverride(String fqdn, int meteredOverride) {}
        public void setMacRandomizationSettingPasspointEnabled(String fqdn, boolean enable) {}
        public Map getAllMatchingFqdnsForScanResults(List scanResults) { return null; }
        public Map getAllMatchingPasspointProfilesForScanResults(List scanResults) { return null; }
        public Map getMatchingOsuProviders(List scanResults) { return null; }
        public Map getMatchingPasspointConfigsForOsuProviders(List osuProviders) { return null; }
        public Map getMatchingScanResults(List wifiConfigs, List scanResults, String packageName, String featureId) { return null; }
        public List getWifiConfigsForPasspointProfiles(List fqdnList) { return null; }
        public List getWifiConfigForMatchedNetworkSuggestionsSharedWithUser(List scanResults) { return null; }
        public List getNetworkSuggestions(String packageName) { return null; }
        public int addNetworkSuggestions(List networkSuggestions, String packageName, String featureId) { return 0; }
        public int removeNetworkSuggestions(List networkSuggestions, String packageName, int action) { return 0; }
        public List getUsableChannels(int band, int mode, int filter, String packageName, Bundle extras) { return null; }
        public void getWifiActivityEnergyInfoAsync(IOnWifiActivityEnergyInfoListener listener) {}
        public void queryLastConfiguredTetheredApPassphraseSinceBoot(IStringListener listener) {}
        public void queryAutojoinGlobal(IBooleanListener listener) {}
        public void registerScanResultsCallback(IScanResultsCallback callback) {}
        public void unregisterScanResultsCallback(IScanResultsCallback callback) {}
        public void registerTrafficStateCallback(ITrafficStateCallback callback) {}
        public void unregisterTrafficStateCallback(ITrafficStateCallback callback) {}
        public void registerSoftApCallback(ISoftApCallback callback) {}
        public void unregisterSoftApCallback(ISoftApCallback callback) {}
        public void registerSubsystemRestartCallback(ISubsystemRestartCallback callback) {}
        public void unregisterSubsystemRestartCallback(ISubsystemRestartCallback callback) {}
        public void registerDriverCountryCodeChangedListener(IOnWifiDriverCountryCodeChangedListener listener, String packageName, String featureId) {}
        public void unregisterDriverCountryCodeChangedListener(IOnWifiDriverCountryCodeChangedListener listener) {}
        public void registerNetworkRequestMatchCallback(INetworkRequestMatchCallback callback) {}
        public void unregisterNetworkRequestMatchCallback(INetworkRequestMatchCallback callback) {}
        public void addWifiNetworkStateChangedListener(IWifiNetworkStateChangedListener listener) {}
        public void removeWifiNetworkStateChangedListener(IWifiNetworkStateChangedListener listener) {}
        public void startRestrictingAutoJoinToSubscriptionId(int subscriptionId) {}
        public void stopRestrictingAutoJoinToSubscriptionId() {}
        public void startSubscriptionProvisioning(OsuProvider provider, IProvisioningCallback callback) {}
        public boolean setWifiScoringEnabled(boolean enabled) { return true; }
        public int getStaConcurrencyForMultiInternetMode() { return 0; }
        public int getMaxNumberOfChannelsPerRequest() { return 16; }
        public boolean isThirdPartyAppEnablingWifiConfirmationDialogEnabled() { return false; }
        public void setThirdPartyAppEnablingWifiConfirmationDialogEnabled(boolean enable) {}
        public boolean isDefaultCoexAlgorithmEnabled() { return false; }
        public List getSsidsAllowlist(String packageName) { return null; }
        public String[] getOemPrivilegedWifiAdminPackages() { return null; }
    }
}
