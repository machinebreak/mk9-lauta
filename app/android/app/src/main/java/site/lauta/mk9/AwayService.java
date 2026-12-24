package site.lauta.mk9;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

/**
 * mk9-lauta (2026-12-23): what the game goes on with out of the screen (mk9_background.cpp): a room whose code the
 * player is sending through another app, an online fight, the copy of the disc, a download. Android stops an app's
 * threads a few seconds after it leaves the screen, unless a service of its own says in a notification what it is still
 * doing: this one, for a limited time, while there is something to do. The news of the room (who came in, the fight
 * starts) are notifications of their own.
 */
public class AwayService extends Service {
    private static final int ID_GOES_ON = 1, ID_NEWS = 2;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    // the main thread's
    private static AwayService current;   // running
    private static boolean starting;      // asked for: its onStartCommand is still to come
    private static boolean wanted;
    private static String channelName = "", title = "", text = "";
    private static long longestMs;

    private PowerManager.WakeLock awake;
    private final Runnable end = () -> {
        Log.i(MK9Activity.TAG, "the longest time in the background is over");
        wanted = false;
        stopSelf();
    };

    /** The notification with these words, and the process running for it (any thread; again: other words). */
    static void keep(Context context, String channel, String newTitle, String newText, int minutes) {
        final Context app = context.getApplicationContext();
        MAIN.post(() -> {
            channelName = channel;
            title = newTitle;
            text = newText;
            longestMs = minutes * 60000L;
            wanted = true;
            if (current != null) {
                current.show();
            } else if (!starting) {
                try {
                    // (Android allows it for a few seconds after the game left the screen)
                    app.startForegroundService(new Intent(app, AwayService.class));
                    starting = true;
                } catch (RuntimeException e) {
                    Log.w(MK9Activity.TAG, "Android does not let the game go on in the background", e);
                }
            }
        });
    }

    /** Nothing goes on any more (any thread). */
    static void stop() {
        MAIN.post(() -> {
            wanted = false;
            if (current != null) {
                current.stopSelf();
            }
            // (one still starting has to show its notification before it may stop: onStartCommand)
        });
    }

    /** News of the room, with a sound (any thread). */
    static void tell(Context context, String channel, String newsTitle, String newsText) {
        Context app = context.getApplicationContext();
        NotificationManager manager = app.getSystemService(NotificationManager.class);
        manager.createNotificationChannel(
                new NotificationChannel("news", channel, NotificationManager.IMPORTANCE_HIGH));
        manager.notify(ID_NEWS, build(app, "news", newsTitle, newsText).setAutoCancel(true)
                .setCategory(Notification.CATEGORY_MESSAGE).build());
    }

    /** The player is back: the news are seen. */
    static void forgetNews(Context context) {
        context.getApplicationContext().getSystemService(NotificationManager.class).cancel(ID_NEWS);
    }

    private static Notification.Builder build(Context app, String channel, String withTitle, String withText) {
        // as the launcher's icon does: the game as it was
        Intent open = new Intent(app, MK9Activity.class).setAction(Intent.ACTION_MAIN)
                .addCategory(Intent.CATEGORY_LAUNCHER).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return new Notification.Builder(app, channel)
                .setSmallIcon(R.drawable.ic_notice)
                .setColor(0xFFC4972F)
                .setContentTitle(withTitle)
                .setContentText(withText)
                .setStyle(new Notification.BigTextStyle().bigText(withText))
                .setContentIntent(PendingIntent.getActivity(app, 0, open,
                        PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
    }

    private void show() {
        NotificationManager manager = getSystemService(NotificationManager.class);
        manager.createNotificationChannel(
                new NotificationChannel("away", channelName, NotificationManager.IMPORTANCE_LOW));
        Notification.Builder builder = build(this, "away", title, text).setOngoing(true).setOnlyAlertOnce(true)
                .setCategory(Notification.CATEGORY_SERVICE);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            // at once: since Android 12 it would not show for 10 s
            builder.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        }
        Notification notification = builder.build();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(ID_GOES_ON, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(ID_GOES_ON, notification);
        }
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        starting = false;
        current = this;
        try {
            show();
        } catch (RuntimeException e) {
            Log.w(MK9Activity.TAG, "no notification: the game cannot go on in the background", e);
            wanted = false;
        }
        if (!wanted) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (awake == null) {
            // with the screen off the processor would sleep, and the room with it
            awake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "mk9:away");
            awake.setReferenceCounted(false);
        }
        awake.acquire(longestMs);
        MAIN.removeCallbacks(end);
        MAIN.postDelayed(end, longestMs);
        Log.i(MK9Activity.TAG, "the game goes on in the background: " + title);
        return START_NOT_STICKY;  // ended by Android with the game: there is nothing to go on with
    }

    @Override
    public void onDestroy() {
        MAIN.removeCallbacks(end);
        if (awake != null && awake.isHeld()) {
            awake.release();
        }
        if (current == this) {
            current = null;
        }
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
