/* SPDX-License-Identifier: MIT */
package android.database;

public class MatrixCursor implements Cursor {
    public MatrixCursor(String[] columnNames) {}
    public void addRow(Object[] columnValues) {}
    @Override public int getColumnIndex(String columnName) { return -1; }
    @Override public String getString(int columnIndex) { return null; }
    @Override public long getLong(int columnIndex) { return 0; }
    @Override public boolean moveToFirst() { return false; }
    @Override public void close() {}
}
