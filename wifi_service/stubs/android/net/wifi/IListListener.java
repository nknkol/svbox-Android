package android.net.wifi;

import android.os.RemoteException;
import java.util.List;

public interface IListListener { void onResult(List value) throws RemoteException; }
