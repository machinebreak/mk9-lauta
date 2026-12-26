package site.lauta.mk9;

import android.content.Context;
import android.provider.Settings;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteOrder;
import java.nio.MappedByteBuffer;
import java.nio.channels.FileChannel;

/**
 * mk9-lauta (2026-12-25): the page of memory where the game says how far its start got (mk9_start_guard.h), as the
 * screens that start it read and write it: a file of the app's own folder, shared with the game's process, so what it
 * said last is there after it dies.
 */
final class StartGuard {
    // the words of the page (mk9_start_guard.cpp Page)
    private static final int PHASE = 4, AWAY = 8, WAS_AWAY = 12, LAUNCHED = 16, FAILURES = 24, CRASHED = 48, PID = 72,
            BOOT = 76, TESTING = 84;
    private static final int SIZE = 4096;

    private static MappedByteBuffer page;

    private StartGuard() {}

    private static synchronized MappedByteBuffer page(Context context) {
        if (page == null) {
            File file = new File(context.getFilesDir(), "start_guard");
            try (RandomAccessFile f = new RandomAccessFile(file, "rw")) {
                if (f.length() < SIZE) {
                    f.setLength(SIZE);
                }
                page = f.getChannel().map(FileChannel.MapMode.READ_WRITE, 0, SIZE);
                page.order(ByteOrder.LITTLE_ENDIAN);
            } catch (IOException e) {
                Log.w(GameActivity.TAG, "no start guard", e);
                page = (MappedByteBuffer) java.nio.ByteBuffer.allocateDirect(SIZE).order(ByteOrder.LITTLE_ENDIAN);
            }
        }
        return page;
    }

    /** The game's activity begins in a new process: whether the last one ended out of the screen, where Android may. */
    static void begins(Context context) {
        MappedByteBuffer p = page(context);
        p.putInt(WAS_AWAY, p.getInt(AWAY));
        p.putInt(AWAY, 0);
        p.putInt(BOOT, Settings.Global.getInt(context.getContentResolver(), Settings.Global.BOOT_COUNT, 0));
    }

    /** The process of the run before this one, while this one has not begun (0: not known). */
    static int lastPid(Context context) {
        return page(context).getInt(PID);
    }

    /** The game went out of the screen, or came back. (One that is dying goes out of it too: it was in front.) */
    static void away(Context context, boolean away) {
        MappedByteBuffer p = page(context);
        p.putInt(AWAY, away && p.getInt(CRASHED) == 0 ? 1 : 0);
    }

    /** The game's process is about to be ended because it was asked to. */
    static void endedWell(Context context) {
        page(context).putInt(PHASE, 0);
    }

    /** StartActivity opens the game. */
    static void launched(Context context) {
        MappedByteBuffer p = page(context);
        p.putInt(LAUNCHED, p.getInt(LAUNCHED) + 1);
    }

    /** Whether the game closed by itself (or never got to run): what is left of a run that nobody ended. */
    static boolean failed(Context context) {
        MappedByteBuffer p = page(context);
        return p.getInt(PHASE) != 0 || p.getInt(LAUNCHED) > 0;
    }

    /** The run that ended was the GPU's test, and it has not finished: it goes on after what ended it. */
    static boolean testing(Context context) {
        return page(context).getInt(TESTING) != 0;
    }

    /** Runs in a row that closed by themselves, without the last one. */
    static int failures(Context context) {
        return page(context).getInt(FAILURES);
    }
}
