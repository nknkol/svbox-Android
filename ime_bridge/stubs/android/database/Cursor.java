/* SPDX-License-Identifier: MIT */
package android.database;

import java.io.Closeable;

public interface Cursor extends Closeable {
    int getColumnIndex(String columnName);
    String getString(int columnIndex);
    long getLong(int columnIndex);
    boolean moveToFirst();
    @Override
    void close();
}
