package android.net.wifi;

import android.os.RemoteException;
import android.os.connectivity.WifiActivityEnergyInfo;
import java.util.List;

public interface IActionListener {
    void onSuccess() throws RemoteException;
    void onFailure(int reason) throws RemoteException;
}
