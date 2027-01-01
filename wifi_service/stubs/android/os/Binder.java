package android.os;

import java.io.FileDescriptor;
import java.io.PrintWriter;

public class Binder implements IBinder {
    public static long clearCallingIdentity() { return 0L; }
    public static void restoreCallingIdentity(long token) {}
    public IInterface queryLocalInterface(String descriptor) { return null; }
    public boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        return false;
    }
    protected void dump(FileDescriptor fd, PrintWriter fout, String[] args) {}
}
