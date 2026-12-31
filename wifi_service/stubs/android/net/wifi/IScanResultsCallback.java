package android.net.wifi;

import android.os.RemoteException;

public interface IScanResultsCallback {
    void onScanResultsAvailable() throws RemoteException;
}
