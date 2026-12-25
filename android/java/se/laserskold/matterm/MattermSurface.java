package se.laserskold.matterm;

import android.content.Context;
import android.os.Build;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

// SDL's surface, with the fingers passed on by the app itself. SDL scales a finger by the size its
// surface last had (surfaceChanged), and on some phones that is now and then another size than the
// view's (172 pixels less, or 0, while the keyboard is up): a finger then came a eighth too far
// from the top, or at the edge, and a slow scroll jumped back and forth. Here a finger is scaled
// by the view's own size, as Android measures the position, and handed to SDL as SDL does
// (SDLSurface.onTouch); a mouse still goes SDL's way. While a scroll record is made (palette:
// Record scrolling) each event is noted too.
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
        final int source = event.getSource();
        final float width = getWidth(), height = getHeight();
        if (source == InputDevice.SOURCE_MOUSE
            || source == (InputDevice.SOURCE_MOUSE | InputDevice.SOURCE_TOUCHSCREEN)
            || width <= 0 || height <= 0) {
            return super.onTouch(v, event);
        }
        int device = event.getDeviceId();
        if (device < 0) {
            device -= 1; // -1 is SDL's for made-up events (as SDL does).
        }
        final int action = event.getActionMasked();
        switch (action) {
        case MotionEvent.ACTION_MOVE:
            for (int i = 0; i < event.getPointerCount(); ++i) {
                send(device, event, i, action, width, height);
            }
            break;
        case MotionEvent.ACTION_DOWN:
        case MotionEvent.ACTION_UP:
            send(device, event, 0, action, width, height);
            break;
        case MotionEvent.ACTION_POINTER_DOWN:
        case MotionEvent.ACTION_POINTER_UP:
            send(device, event, event.getActionIndex(), action, width, height);
            break;
        case MotionEvent.ACTION_CANCEL:
            for (int i = 0; i < event.getPointerCount(); ++i) {
                send(device, event, i, MotionEvent.ACTION_UP, width, height);
            }
            break;
        default:
            break;
        }
        return true;
    }

    private static void send(int device, MotionEvent event, int i, int action, float width, float height) {
        final float pressure = Math.min(event.getPressure(i), 1.0f);
        final float y = event.getY(i) / height;
        if (recording) {
            nativeTouchPassed(action, event.getPointerId(i), y, height);
        }
        SDLActivity.onNativeTouch(device, event.getPointerId(i), action, event.getX(i) / width, y, pressure);
    }

    private static native void nativeTouchPassed(int action, int id, float y, float height);

    private static native void nativeTouchSample(int action, int pointers, int id, float y, float rawY,
                                                 int viewHeight, int viewTop, int history, int tool,
                                                 int source);
}
