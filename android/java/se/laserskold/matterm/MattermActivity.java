package se.laserskold.matterm;

import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.view.WindowInsets;
import android.webkit.MimeTypeMap;

import org.libsdl.app.SDLActivity;

// SDL's activity runs libmain.so's SDL_main; matterm's C++ does the rest.
public class MattermActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL2", "ssh", "main"};
    }

    // SDL's surface with the scroll record's view of the fingers (MattermSurface).
    @Override
    protected org.libsdl.app.SDLSurface createSDLSurface(android.content.Context context) {
        return new MattermSurface(context);
    }

    // Called from C++ when a scroll record starts or stops.
    public static void recordTouches(boolean on) {
        MattermSurface.recording = on;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // From Android 15 an app draws under the status bar, the navigation bar and the keyboard,
        // and adjustResize no longer shrinks the window. The layout is padded by what they cover
        // instead: SDL's surface gets smaller, SDL reports the new size, and the terminal and its
        // row of extra keys stay above the keyboard. (Before Android 11 adjustResize still works.)
        if (Build.VERSION.SDK_INT >= 30 && mLayout != null) {
            mLayout.setOnApplyWindowInsetsListener((view, insets) -> {
                Insets covered = insets.getInsets(WindowInsets.Type.systemBars()
                                                  | WindowInsets.Type.displayCutout()
                                                  | WindowInsets.Type.ime());
                view.setPadding(covered.left, covered.top, covered.right, covered.bottom);
                return WindowInsets.CONSUMED;
            });
            mLayout.requestApplyInsets();
        }
    }

    // Files to send to a computer and places to save fetched ones: the system's own picker
    // (Storage Access Framework), so the app needs no permission to the phone's storage. The
    // chosen document is opened here and its descriptor handed to the C++ side, which reads or
    // writes it (app/mobile/main.cpp, takeDocuments) and closes it.
    private static final int SEND = 1, SAVE = 2, REQUEST = 0x4d00;

    // Called from C++ (any thread): SEND opens a document, SAVE creates one named `name`.
    public void pickDocument(int purpose, String name) {
        runOnUiThread(() -> {
            Intent intent = new Intent(purpose == SEND ? Intent.ACTION_OPEN_DOCUMENT : Intent.ACTION_CREATE_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            // Saving: the type that goes with the name's extension, so that a name taken already
            // becomes "notes (1).txt", not "notes.txt (1)".
            intent.setType(purpose == SEND ? "*/*" : typeOf(name));
            if (purpose == SAVE) {
                intent.putExtra(Intent.EXTRA_TITLE, name);
            }
            try {
                startActivityForResult(intent, REQUEST + purpose);
            } catch (Exception e) {
                nativeDocument(purpose, -1, "no file picker: " + e.getMessage(), -1);
            }
        });
    }

    private static String typeOf(String name) {
        int dot = name == null ? -1 : name.lastIndexOf('.');
        if (dot > 0 && dot < name.length() - 1) {
            String type = MimeTypeMap.getSingleton().getMimeTypeFromExtension(
                name.substring(dot + 1).toLowerCase(java.util.Locale.ROOT));
            if (type != null) {
                return type;
            }
        }
        return "application/octet-stream";
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        if (request != REQUEST + SEND && request != REQUEST + SAVE) {
            super.onActivityResult(request, result, data);
            return;
        }
        int purpose = request - REQUEST;
        Uri uri = data == null ? null : data.getData();
        if (result != RESULT_OK || uri == null) {
            nativeDocument(purpose, -1, "", -1); // Cancelled.
            return;
        }
        String name = "";
        long size = -1;
        try (Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int n = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                int s = c.getColumnIndex(OpenableColumns.SIZE);
                if (n >= 0 && !c.isNull(n)) {
                    name = c.getString(n);
                }
                if (s >= 0 && !c.isNull(s)) {
                    size = c.getLong(s);
                }
            }
        } catch (Exception e) {
            // The name and size are only shown.
        }
        try {
            ParcelFileDescriptor file = getContentResolver().openFileDescriptor(uri, purpose == SEND ? "r" : "wt");
            if (file == null) {
                nativeDocument(purpose, -1, "the document could not be opened", -1);
                return;
            }
            nativeDocument(purpose, file.detachFd(), name, size);
        } catch (Exception e) {
            nativeDocument(purpose, -1, String.valueOf(e.getMessage()), -1);
        }
    }

    // Called from C++ (app/mobile/main.cpp, keepAlive) when a connection begins, changes or ends
    // (title null): ConnectionService keeps the app going in the background meanwhile.
    private boolean askedToNotify = false;

    public void connection(String title, String text) {
        runOnUiThread(() -> {
            Intent intent = new Intent(this, ConnectionService.class);
            if (title == null) {
                stopService(intent);
                return;
            }
            // From Android 13 the notification needs a permission; the service is kept without it
            // (the notification is then only in the system's list of running apps).
            if (Build.VERSION.SDK_INT >= 33 && !askedToNotify &&
                checkSelfPermission("android.permission.POST_NOTIFICATIONS") != PackageManager.PERMISSION_GRANTED) {
                askedToNotify = true;
                requestPermissions(new String[] {"android.permission.POST_NOTIFICATIONS"}, REQUEST);
            }
            intent.putExtra(ConnectionService.TITLE, title);
            intent.putExtra(ConnectionService.TEXT, text);
            try {
                if (Build.VERSION.SDK_INT >= 26) {
                    startForegroundService(intent);
                } else {
                    startService(intent);
                }
            } catch (Exception e) {
                // Not allowed now (the app is not in front): the connection goes on without it.
            }
        });
    }

    @Override
    protected void onDestroy() {
        stopService(new Intent(this, ConnectionService.class));
        super.onDestroy();
    }

    private static native void nativeDocument(int purpose, int fd, String name, long size);
}
