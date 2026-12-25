package se.laserskold.matterm;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;

// Keeps the app going while another app is in front: as long as a connection is up, Android
// shows this service's notification and neither freezes nor ends the app, so that forwarded
// ports stay open (a browser on the phone can use them) and the terminal is there when one
// comes back. It does nothing itself: the connection runs in the native code's own thread.
// Started and stopped by MattermActivity.connection.
public class ConnectionService extends Service {
    static final String TITLE = "title", TEXT = "text";
    private static final String CHANNEL = "connection";
    private static final int ID = 1;

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String title = intent == null ? null : intent.getStringExtra(TITLE);
        String text = intent == null ? null : intent.getStringExtra(TEXT);
        Notification notification = notification(title == null ? "matterm" : title, text == null ? "" : text);
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(ID, notification);
        }
        // Not started again by the system after the app was ended: there is no connection then.
        return START_NOT_STICKY;
    }

    @SuppressWarnings("deprecation")
    private Notification notification(String title, String text) {
        Notification.Builder builder;
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationManager manager = getSystemService(NotificationManager.class);
            if (manager.getNotificationChannel(CHANNEL) == null) {
                // Quiet: it is there to say the connection is kept, not to call for attention.
                NotificationChannel channel = new NotificationChannel(CHANNEL, "Connection",
                                                                      NotificationManager.IMPORTANCE_LOW);
                channel.setDescription("Shown while matterm keeps a connection to a computer");
                channel.setShowBadge(false);
                manager.createNotificationChannel(channel);
            }
            builder = new Notification.Builder(this, CHANNEL);
        } else {
            builder = new Notification.Builder(this).setPriority(Notification.PRIORITY_LOW);
        }
        Intent open = new Intent(this, MattermActivity.class);
        open.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
        int immutable = Build.VERSION.SDK_INT >= 23 ? PendingIntent.FLAG_IMMUTABLE : 0;
        PendingIntent tap = PendingIntent.getActivity(this, 0, open, immutable | PendingIntent.FLAG_UPDATE_CURRENT);
        return builder.setSmallIcon(icon())
            .setContentTitle(title)
            .setContentText(text)
            .setContentIntent(tap)
            .setOngoing(true)
            .setShowWhen(false)
            .build();
    }

    // android/res/drawable/ic_notification.xml (the build makes no R class); the app's icon if
    // it is not found.
    private int icon() {
        int id = getResources().getIdentifier("ic_notification", "drawable", "se.laserskold.matterm");
        if (id == 0) {
            id = getResources().getIdentifier("ic_notification", "drawable", getPackageName());
        }
        return id != 0 ? id : getApplicationInfo().icon;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        // Swiped away from the recent apps: the user is done with it.
        stopSelf();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
