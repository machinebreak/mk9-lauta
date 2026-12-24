package site.lauta.mk9;

import android.annotation.TargetApi;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Comparator;
import java.util.Date;
import java.util.Locale;

/**
 * mk9-lauta (2026-12-22): how the game's processes ended, as Android 11 and later keep it, for the log and the notice of
 * a game that closed by itself (mk9_last_exit.cpp). What Android has of a crash or a freeze (its stacks) goes into
 * logs/, which "MK9 logs" sends.
 */
@TargetApi(Build.VERSION_CODES.R)
final class LastExit {
    private static final String EXITS = "exits";  // the newest end told, and the game's own last restart

    private LastExit() {}

    /** The game ends its own process now to start again (RestartActivity): not an end to tell the player of. */
    static void restarting(Context context) {
        context.getSharedPreferences(EXITS, Context.MODE_PRIVATE).edit().putLong("restart", System.currentTimeMillis())
                .commit();
    }

    /**
     * A line for each end since the last call, the newest first, that begins with its kind: "memory", "freeze" or "crash"
     * for one nobody asked for with the game in front, "ok" for the rest.
     */
    static String read(Context context) {
        StringBuilder out = new StringBuilder();
        try {
            ActivityManager manager = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
            SharedPreferences kept = context.getSharedPreferences(EXITS, Context.MODE_PRIVATE);
            final long told = kept.getLong("told", 0), restart = kept.getLong("restart", 0);
            long newest = told;
            for (ApplicationExitInfo exit : manager.getHistoricalProcessExitReasons(context.getPackageName(), 0, 8)) {
                final long at = exit.getTimestamp();
                if (at <= told) {
                    break;  // (they come newest first)
                }
                newest = Math.max(newest, at);
                if (!context.getPackageName().equals(exit.getProcessName())) {
                    continue;  // RestartActivity's
                }
                final int reason = exit.getReason();
                // RestartActivity ends the game's process for an online room's fight, and back from it
                final boolean own = at > restart - 2000 && at < restart + 30000;
                final boolean front =
                    exit.getImportance() <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND_SERVICE;
                String kind = "ok";
                if (front && !own) {
                    if (reason == ApplicationExitInfo.REASON_LOW_MEMORY) {
                        kind = "memory";
                    } else if (reason == ApplicationExitInfo.REASON_ANR) {
                        kind = "freeze";
                    } else if (reason == ApplicationExitInfo.REASON_CRASH
                            || reason == ApplicationExitInfo.REASON_CRASH_NATIVE
                            || reason == ApplicationExitInfo.REASON_SIGNALED
                            || reason == ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE) {
                        kind = "crash";
                    }
                }
                String[] names = {"unknown", "it ended", "a signal", "low memory", "a Java crash", "a native crash",
                        "not responding", "it did not start", "a permission changed", "too many resources",
                        "the user asked", "the user was stopped", "a dependency died", "another reason", "frozen",
                        "its package changed", "its package was updated"};
                String name = reason >= 0 && reason < names.length ? names[reason] : "reason";
                String description = exit.getDescription();
                out.append(kind).append(": ")
                        .append(new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).format(new Date(at)))
                        .append(", ").append(own ? "started again by the game" : name).append(" (").append(reason)
                        .append("), status ").append(exit.getStatus()).append(", importance ")
                        .append(exit.getImportance()).append(", ").append(exit.getPss() / 1024).append(" MB in use")
                        .append(description != null ? ", " + description.replace('\n', ' ') : "")
                        // (a phone that does not report the memory running out gives this same signal for it)
                        .append(reason == ApplicationExitInfo.REASON_SIGNALED && exit.getStatus() == 9
                                && !ActivityManager.isLowMemoryKillReportSupported() ? ", perhaps low memory" : "")
                        .append('\n');
                keepTrace(context, exit);
            }
            if (newest != told) {
                kept.edit().putLong("told", newest).apply();
            }
        } catch (RuntimeException e) {
            Log.w(MK9Activity.TAG, "no exit reasons", e);
        }
        return out.toString();
    }

    /** Android's stacks of a freeze (text) or a native crash (a tombstone, Android 12 and later), in the logs folder. */
    private static void keepTrace(Context context, ApplicationExitInfo exit) {
        final boolean freeze = exit.getReason() == ApplicationExitInfo.REASON_ANR;
        try (InputStream in = exit.getTraceInputStream()) {
            if (in == null) {
                return;
            }
            File folder = LogsProvider.logsFolder(context);
            String stamp = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.ROOT).format(new Date(exit.getTimestamp()));
            File file = new File(folder, (freeze ? "hang_" : "crash_") + stamp + (freeze ? "_android.txt" : "_android.pb"));
            Files.copy(in, file.toPath(), StandardCopyOption.REPLACE_EXISTING);
            file.setLastModified(exit.getTimestamp());
            // the four newest stay
            File[] traces = folder.listFiles((dir, n) -> n.contains("_android."));
            if (traces != null && traces.length > 4) {
                Arrays.sort(traces, Comparator.comparingLong(File::lastModified).reversed());
                for (int i = 4; i < traces.length; i++) {
                    traces[i].delete();
                }
            }
        } catch (IOException | RuntimeException e) {
            Log.w(MK9Activity.TAG, "no trace of the last end", e);
        }
    }
}
