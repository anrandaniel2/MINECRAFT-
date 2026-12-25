package obsidian;

import android.view.Surface;

/** Opt-in native C++ host; its fixed package matches JNI, independent of the application ID. */
public final class Obsidian {
    static { System.loadLibrary("obsidian_android"); }
    private Obsidian() {}
    public static native void nativeAssets(String root);
    public static native String nativeSurface(Surface surface, int width, int height);
    public static native void nativeDraw();
    public static native void nativeDestroy();
    public static native void nativeTouch(float x, float y);
}
