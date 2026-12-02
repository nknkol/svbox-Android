/* SPDX-License-Identifier: MIT */
package android.content;

import android.net.Uri;

public class ClipData {
    public static class Item {
        public Item(Uri uri) {}
        public Uri getUri() { return null; }
        public CharSequence getText() { return null; }
    }

    public ClipData(CharSequence label, String[] mimeTypes, Item item) {}
    public void addItem(Item item) {}
    public int getItemCount() { return 0; }
    public Item getItemAt(int index) { return null; }
}
