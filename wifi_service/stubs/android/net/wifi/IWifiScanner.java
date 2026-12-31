package android.net.wifi;

import android.os.Binder;
import android.os.Bundle;
import android.os.WorkSource;
import java.util.List;

public interface IWifiScanner {
    abstract class Stub extends Binder implements IWifiScanner {}

    Bundle getAvailableChannels(int band, String packageName, String featureId, Bundle extras);
    boolean isScanning();
    void registerScanListener(IWifiScannerListener listener, String packageName, String featureId);
    void unregisterScanListener(IWifiScannerListener listener, String packageName, String featureId);
    void startBackgroundScan(IWifiScannerListener listener, WifiScanner.ScanSettings settings, WorkSource workSource, String packageName, String featureId);
    void stopBackgroundScan(IWifiScannerListener listener, String packageName, String featureId);
    boolean getScanResults(String packageName, String featureId);
    void startScan(IWifiScannerListener listener, WifiScanner.ScanSettings settings, WorkSource workSource, String packageName, String featureId);
    void stopScan(IWifiScannerListener listener, String packageName, String featureId);
    List<ScanResult> getSingleScanResults(String packageName, String featureId);
    void startPnoScan(IWifiScannerListener listener, WifiScanner.ScanSettings scanSettings, WifiScanner.PnoSettings pnoSettings, String packageName, String featureId);
    void stopPnoScan(IWifiScannerListener listener, String packageName, String featureId);
    void enableVerboseLogging(boolean enabled);
    boolean setScanningEnabled(boolean enable, int tid, String packageName);
}
