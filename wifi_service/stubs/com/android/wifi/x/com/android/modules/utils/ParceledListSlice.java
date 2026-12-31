package com.android.wifi.x.com.android.modules.utils;

import android.os.Parcelable;
import java.util.List;

public class ParceledListSlice<T extends Parcelable> implements Parcelable {
    public ParceledListSlice(List<T> list) {}
    public static <T extends Parcelable> ParceledListSlice<T> emptyList() { return null; }
}
