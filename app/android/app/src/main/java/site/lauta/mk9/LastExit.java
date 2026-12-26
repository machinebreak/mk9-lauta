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
    /** Android 17's limit of memory for each app: a reason of its own since its QPR2 (API 37.2), told in words before. */
    private static final int REASON_MEMORY_LIMITER = 17;

    private LastExit() {}

    /** The game ends its own process now to start again (RestartActivity): not an end to tell the player of. */
    static void restarting(Context context) {
        context.getSharedPreferences(EXITS, Context.MODE_PRIVATE).edit().putLong("restart", System.currentTimeMillis())
                .commit();
    }

    /** The kind of an end: "memory", "freeze" or "crash" for one nobody asked for with the game in front, else "ok". */
    private static String kind(ApplicationExitInfo exit, long restart) {
        final long at = exit.getTimestamp();
        // RestartActivity ends the game's process for an online room's fight, and back from it
        final boolean own = at > restart - 2000 && at < restart + 30000;
        final boolean front =
            exit.getImportance() <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND_SERVICE;
        if (!front || own) {
            return "ok";
        }
        switch (exit.getReason()) {
            case ApplicationExitInfo.REASON_LOW_MEMORY:
            case REASON_MEMORY_LIMITER:
                return "memory";
            case ApplicationExitInfo.REASON_OTHER:
                return String.valueOf(exit.getDescription()).contains("MemoryLimiter") ? "memory" : "ok";
            case ApplicationExitInfo.REASON_ANR:
                return "freeze";
            case ApplicationExitInfo.REASON_SIGNALED:
                // (a phone that does not report the memory running out gives this same signal for it)
                return exit.getStatus() == 9 && !ActivityManager.isLowMemoryKillReportSupported() ? "memory" : "crash";
            case ApplicationExitInfo.REASON_CRASH:
            case ApplicationExitInfo.REASON_CRASH_NATIVE:
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE:
                return "crash";
            default:
                return "ok";
        }
    }

    /** The kind of the end of the game's process of that id; Android knows none: null. */
    static String of(Context context, int pid) {
        try {
            ActivityManager manager = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
            long restart = context.getSharedPreferences(EXITS, Context.MODE_PRIVATE).getLong("restart", 0);
            if (pid <= 0) {
                return null;
            }
            for (ApplicationExitInfo exit : manager.getHistoricalProcessExitReasons(context.getPackageName(), pid, 4)) {
                if (context.getPackageName().equals(exit.getProcessName())) {
                    return kind(exit, restart);
                }
            }
        } catch (RuntimeException e) {
            Log.w(GameActivity.TAG, "no exit reasons", e);
        }
        return null;
    }

    /** The kind of the game's newest end; none since that time (ms): null. */
    static String since(Context context, long time) {
        try {
            ActivityManager manager = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
            long restart = context.getSharedPreferences(EXITS, Context.MODE_PRIVATE).getLong("restart", 0);
            for (ApplicationExitInfo exit : manager.getHistoricalProcessExitReasons(context.getPackageName(), 0, 8)) {
                if (context.getPackageName().equals(exit.getProcessName())) {  // (not the other screens' processes)
                    return exit.getTimestamp() >= time ? kind(exit, restart) : null;
                }
            }
        } catch (RuntimeException e) {
            Log.w(GameActivity.TAG, "no exit reasons", e);
        }
        return null;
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
                    continue;  // RestartActivity's, StartActivity's
                }
                final int reason = exit.getReason();
                final boolean own = at > restart - 2000 && at < restart + 30000;
                String kind = kind(exit, restart);
                String[] names = {"unknown", "it ended", "a signal", "low memory", "a Java crash", "a native crash",
                        "not responding", "it did not start", "a permission changed", "too many resources",
                        "the user asked", "the user was stopped", "a dependency died", "another reason", "frozen",
                        "its package changed", "its package was updated", "more memory than an app may have"};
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
            Log.w(GameActivity.TAG, "no exit reasons", e);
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
            Log.w(GameActivity.TAG, "no trace of the last end", e);
        }
    }
}
