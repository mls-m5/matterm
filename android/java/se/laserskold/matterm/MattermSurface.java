package se.laserskold.matterm;

import android.content.Context;
import android.os.Build;
import android.view.MotionEvent;
import android.view.View;

import org.libsdl.app.SDLSurface;

// SDL's surface, with each finger event noted for the scroll record while one is made (palette:
// Record scrolling): what Android itself said, before SDL scales it. Then SDL gets it unchanged.
public class MattermSurface extends SDLSurface {
    static volatile boolean recording = false;
    private final int[] where = new int[2];

    public MattermSurface(Context context) {
        super(context);
    }

    @Override
    public boolean onTouch(View v, MotionEvent event) {
        if (recording) {
            getLocationOnScreen(where);
            for (int i = 0; i < event.getPointerCount(); ++i) {
                float raw = Build.VERSION.SDK_INT >= 29 ? event.getRawY(i) : event.getRawY();
                nativeTouchSample(event.getActionMasked(), event.getPointerCount(), event.getPointerId(i),
                                  event.getY(i), raw, getHeight(), where[1], event.getHistorySize(),
                                  event.getToolType(i), event.getSource());
            }
        }
        return super.onTouch(v, event);
    }

    private static native void nativeTouchSample(int action, int pointers, int id, float y, float rawY,
                                                 int viewHeight, int viewTop, int history, int tool,
                                                 int source);
}
