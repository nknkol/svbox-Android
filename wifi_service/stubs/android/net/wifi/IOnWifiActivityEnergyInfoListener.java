package android.net.wifi;

import android.os.RemoteException;
import android.os.connectivity.WifiActivityEnergyInfo;

public interface IOnWifiActivityEnergyInfoListener {
    void onWifiActivityEnergyInfo(WifiActivityEnergyInfo info) throws RemoteException;
}
