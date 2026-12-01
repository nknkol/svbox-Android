/* SPDX-License-Identifier: MIT */
package android.net;

import android.os.Parcelable;
import java.util.List;

public abstract class Uri implements Parcelable {
    public static Uri parse(String uriString) { return null; }
    public static String encode(String s) { return null; }
    public static String decode(String s) { return null; }
    public abstract List<String> getPathSegments();
    public abstract String getLastPathSegment();
    public abstract String getScheme();
    public abstract String getPath();
}
