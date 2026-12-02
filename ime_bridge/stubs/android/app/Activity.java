/* SPDX-License-Identifier: MIT */
package android.app;

import android.content.Context;
import android.content.Intent;
import android.os.Bundle;

public class Activity extends Context {
    public static final int RESULT_CANCELED = 0;
    public static final int RESULT_OK = -1;

    protected void onCreate(Bundle savedInstanceState) {}
    protected void onDestroy() {}
    public Intent getIntent() { return null; }
    public final void setResult(int resultCode) {}
    public final void setResult(int resultCode, Intent data) {}
    public void finish() {}
    public boolean isFinishing() { return false; }
    public boolean isDestroyed() { return false; }
}
