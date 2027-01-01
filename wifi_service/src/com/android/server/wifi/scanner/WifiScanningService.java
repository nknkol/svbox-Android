/* SPDX-License-Identifier: MIT */
package com.android.server.wifi.scanner;

import android.content.Context;
import android.net.wifi.IWifiScanner;
import android.net.wifi.IWifiScannerListener;
import android.net.wifi.ScanResult;
import android.net.wifi.WifiScanner;
import android.os.Bundle;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.WorkSource;
import android.util.Log;
import com.android.server.SystemService;

import java.util.Collections;
import java.util.List;

/** Lightweight IWifiScanner stub for SVBox Android 14 virtual Wi-Fi. */
public final class WifiScanningService extends SystemService {
    private static final String TAG = "SvboxWifiScanning";

    public WifiScanningService(Context context) {
        super(context);
    }

    @Override
    public void onStart() {
        Log.i(TAG, "Registering virtual wifiscanner service");
        publishBinderService(Context.WIFI_SCANNING_SERVICE, new IWifiScanner.Stub() {
            @Override
            public Bundle getAvailableChannels(int band, String packageName, String featureId, Bundle extras) {
                return new Bundle();
            }

            @Override
            public boolean isScanning() {
                return false;
            }

            @Override
            public void registerScanListener(IWifiScannerListener listener, String packageName, String featureId) {}

            @Override
            public void unregisterScanListener(IWifiScannerListener listener, String packageName, String featureId) {}

            @Override
            public void startBackgroundScan(IWifiScannerListener listener, WifiScanner.ScanSettings settings,
                    WorkSource workSource, String packageName, String featureId) {}

            @Override
            public void stopBackgroundScan(IWifiScannerListener listener, String packageName, String featureId) {}

            @Override
            public boolean getScanResults(String packageName, String featureId) {
                return true;
            }

            @Override
            public void startScan(IWifiScannerListener listener, WifiScanner.ScanSettings settings,
                    WorkSource workSource, String packageName, String featureId) {}

            @Override
            public void stopScan(IWifiScannerListener listener, String packageName, String featureId) {}

            @Override
            public List<ScanResult> getSingleScanResults(String packageName, String featureId) {
                return Collections.emptyList();
            }

            @Override
            public void startPnoScan(IWifiScannerListener listener, WifiScanner.ScanSettings scanSettings,
                    WifiScanner.PnoSettings pnoSettings, String packageName, String featureId) {}

            @Override
            public void stopPnoScan(IWifiScannerListener listener, String packageName, String featureId) {}

            @Override
            public void enableVerboseLogging(boolean enabled) {}

            @Override
            public boolean setScanningEnabled(boolean enable, int tid, String packageName) {
                return true;
            }

            @Override
            public IInterface queryLocalInterface(String descriptor) {
                return null;
            }

            @Override
            public boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
                try {
                    return super.onTransact(code, data, reply, flags);
                } catch (UnsupportedOperationException | AbstractMethodError | NoSuchMethodError e) {
                    if (reply != null) {
                        reply.writeNoException();
                        reply.writeInt(0);
                    }
                    return true;
                }
            }
        });
    }
}
