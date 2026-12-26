package site.lauta.mk9;

import android.Manifest;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.PowerManager;
import android.provider.DocumentsContract;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ProgressBar;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * MK9 by Lauta: SDL's activity with the port's native libraries (docs/android/plan.md). The game itself is
 * libmain.so, started through SDL_main; this class grows the Android-only pieces as the port needs them: the game's
 * arguments and its start again with new ones (an online room's fight, back from it: the PC starts a new process,
 * here RestartActivity does it), the Wi-Fi low-latency lock during an online session.
 *
 * (2026-12-25: the app's icon opens StartActivity, which starts this one and stays below it: what there is on the screen
 * when the game's process ends by itself.)
 */
public class GameActivity extends SDLActivity {
    static final String TAG = "mk9";
    static final String EXTRA_ARGS = "site.lauta.mk9.ARGS";
    private static final int REQUEST_NOTIFICATIONS = 9009;  // (SDL's own count from 1)

    private String[] arguments;
    private String[] pendingRestart;
    private boolean restartAfterFailure;  // the pending one is startAgain's
    private boolean resumed;
    private boolean madeAgain;  // by Android, in a new process: it had ended the game's while the player was elsewhere
    private static boolean made;  // one of this process's: SDL lives once in each
    private boolean pickingDisc;  // the picker of the disc's image is in front
    private String pickedBefore;  // its answer, for a game that Android ended behind it
    private WifiManager.WifiLock wifiLock;

    @Override
    protected String[] getLibraries() {
        // Dependencies first: the C++ runtime, SDL, the ReXGlue runtime; then the game. The SDK's RelWithDebInfo
        // builds name their libraries with an "rd" suffix (CMAKE_RELWITHDEBINFO_POSTFIX), SDL's included.
        return new String[] { "c++_shared", "SDL3rd", "rexruntimerd", "main" };
    }

    /**
     * The game's command line: none for a start from the launcher, the ones restartWith gave for a start again. A
     * start from the recent apps after Android ended the process gets none either (that room is gone by then). Read
     * once: the game asks for them again to start the next one (mk9_platform.cpp OwnArguments).
     */
    @Override
    protected synchronized String[] getArguments() {
        if (arguments == null) {
            Intent intent = getIntent();
            String[] given = intent != null ? intent.getStringArrayExtra(EXTRA_ARGS) : null;
            boolean fromHistory =
                intent != null && (intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) != 0;
            arguments = given != null && !fromHistory && !madeAgain ? given : new String[0];
        }
        return arguments;
    }

    /**
     * The game starts again with these arguments (called by the game, mk9_platform.cpp StartDetached): a new process,
     * as on the PC, which RestartActivity starts after ending this one. Android lets an app start an activity only
     * while it is in front: a game in the background starts again when the player comes back to it.
     */
    public boolean restartWith(String[] args) {
        synchronized (this) {
            pendingRestart = args;
            restartAfterFailure = false;
        }
        runOnUiThread(this::restartIfResumed);
        return true;
    }

    /**
     * mk9-lauta (2026-12-25): the same after a failure of the renderer (mk9_start_guard.cpp): the next start finds what
     * this one left there and goes on with other graphics settings.
     */
    public boolean startAgain(String[] args) {
        synchronized (this) {
            pendingRestart = args;
            restartAfterFailure = true;
        }
        runOnUiThread(() -> {
            Toast.makeText(this, R.string.starts_again, Toast.LENGTH_LONG).show();
            restartIfResumed();
        });
        return true;
    }

    /**
     * The picker of the disc's image opens at the phone's Download folder. Its own start, "Recent", shows nothing of a
     * file that came by cable or that a browser did not tell Android about. (A picture's picker stays there.)
     */
    @Override
    public void startActivityForResult(Intent intent, int requestCode) {
        if (Intent.ACTION_OPEN_DOCUMENT.equals(intent.getAction())) {
            String[] types = intent.getStringArrayExtra(Intent.EXTRA_MIME_TYPES);
            String type = types != null && types.length > 0 ? types[0] : intent.getType();
            pickingDisc = type == null || !type.startsWith("image/");
            if (pickingDisc) {
                intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI, DocumentsContract.buildDocumentUri(
                        "com.android.externalstorage.documents", "primary:" + Environment.DIRECTORY_DOWNLOADS));
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            }
        }
        super.startActivityForResult(intent, requestCode);
    }

    /**
     * mk9-lauta (2026-12-25): the picker's answer. A phone short of memory (or told not to keep activities) ends the
     * game while its player looks for the file; Android makes this activity again to give it the answer, in a process
     * where SDL asked for nothing: it is kept for the installer, which starts with it (mk9_installer.cpp).
     */
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (madeAgain && pickingDisc) {
            Uri chosen = resultCode == RESULT_OK && data != null ? data.getData() : null;
            if (chosen != null) {
                try {
                    getContentResolver().takePersistableUriPermission(chosen, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } catch (RuntimeException e) {
                    Log.w(TAG, "the disc's image can be read only for now", e);
                }
                synchronized (this) {
                    pickedBefore = chosen.toString();
                }
                Log.i(TAG, "the disc's image was chosen for a game Android had ended meanwhile");
            }
        }
        pickingDisc = false;
        super.onActivityResult(requestCode, resultCode, data);
    }

    /** That answer, once ("" when there is none): called by the installer, any thread. */
    public synchronized String pickedBefore() {
        String picked = pickedBefore;
        pickedBefore = null;
        return picked != null ? picked : "";
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("pickingDisc", pickingDisc);
    }

    /** The start again is still to come: the game is not in front (called by the game, any thread). */
    public synchronized boolean restartWaits() {
        return pendingRestart != null;
    }

    private void restartIfResumed() {
        String[] args;
        boolean failure;
        synchronized (this) {
            if (!resumed || pendingRestart == null) {
                return;
            }
            args = pendingRestart;
            failure = restartAfterFailure;
            pendingRestart = null;
        }
        startInAnotherProcess(args, failure);
    }

    private void startInAnotherProcess(String[] args, boolean failure) {
        Intent next = StartActivity.asTheIcon(this);
        next.putExtra(EXTRA_ARGS, args);
        next.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK);
        Intent restart = new Intent(this, RestartActivity.class);
        restart.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        restart.putExtra(RestartActivity.EXTRA_NEXT, next);
        restart.putExtra(RestartActivity.EXTRA_PID, android.os.Process.myPid());
        LastExit.restarting(this);
        if (!failure) {
            StartGuard.endedWell(this);
        }
        try {
            startActivity(restart);
            Log.i(TAG, "the game starts again (" + args.length + " arguments)");
        } catch (RuntimeException e) {
            Log.e(TAG, "the game could not start again", e);
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }

    /**
     * Android's installer on a downloaded update (called by the game: mk9_updater.cpp, its signature already checked):
     * the APK is served to it by LogsProvider ("update/"); the player confirms, and Android asks once to allow installs
     * from MK9.
     */
    public boolean installUpdate(String path) {
        java.io.File apk = new java.io.File(path);
        if (!apk.isFile()) {
            return false;
        }
        Uri uri = new Uri.Builder().scheme("content").authority(getPackageName() + ".logs").appendPath("update")
                .appendPath(apk.getName()).build();
        Intent install = new Intent(Intent.ACTION_VIEW);
        install.setDataAndType(uri, "application/vnd.android.package-archive");
        // a new task of its own (CLEAR_TASK): an installer task left open by the last update (its "App installed",
        // never closed) came back instead of this one's confirmation
        install.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK
                | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        try {
            startActivity(install);
            return true;
        } catch (ActivityNotFoundException e) {
            Log.e(TAG, "no installer for the update", e);
            return false;
        }
    }

    /** The "MK9 logs" menu (LogsActivity) from inside the game (F2 > Acerca de). */
    public boolean shareLogs() {
        try {
            startActivity(new Intent(this, LogsActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    .putExtra(LogsActivity.EXTRA_SHARE, true));
            return true;
        } catch (RuntimeException e) {
            Log.e(TAG, "no logs menu", e);
            return false;
        }
    }

    /**
     * mk9-lauta (2026-12-16): the phone's heat for the game's "[perf]" log line (mk9_frame_counter.cpp, once a minute):
     * Android's thermal status (0 none, 1 light, 2 moderate, 3 severe: the system slows the phone down from here, 4
     * critical...), its headroom (Android 11 and later; 1.0 = where it starts slowing down) and the battery's
     * temperature. Called from a thread of the game's own.
     */
    public String thermalState() {
        StringBuilder out = new StringBuilder();
        try {
            PowerManager power = (PowerManager) getSystemService(Context.POWER_SERVICE);
            if (power != null) {
                int status = power.getCurrentThermalStatus();
                String[] names = {"none", "light", "moderate", "severe", "critical", "emergency", "shutdown"};
                out.append("thermal ").append(status)
                        .append(status >= 0 && status < names.length ? " (" + names[status] + ")" : "");
                if (Build.VERSION.SDK_INT >= 30) {
                    float headroom = power.getThermalHeadroom(10);
                    if (!Float.isNaN(headroom)) {
                        out.append(", headroom ").append(String.format(java.util.Locale.ROOT, "%.2f", headroom));
                    }
                }
            }
            Intent battery = registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            if (battery != null) {
                int tenths = battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);
                if (tenths != Integer.MIN_VALUE) {
                    out.append(out.length() > 0 ? ", " : "").append("battery ")
                            .append(String.format(java.util.Locale.ROOT, "%.1f", tenths / 10.0)).append(" C");
                }
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "no thermal state", e);
        }
        return out.toString();
    }

    /**
     * mk9-lauta (2026-12-16): the network an online session starts on, for its log ("wifi", "mobile", "ethernet",
     * "vpn", "other", "none"): the testers' sessions over Wi-Fi and mobile data told apart. A thread of the game's own.
     */
    public String networkType() {
        try {
            ConnectivityManager manager = (ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE);
            Network network = manager != null ? manager.getActiveNetwork() : null;
            NetworkCapabilities caps = network != null ? manager.getNetworkCapabilities(network) : null;
            if (caps == null) {
                return "none";
            }
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) {
                return "vpn";
            }
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) {
                return "wifi";
            }
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) {
                return "mobile";
            }
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) {
                return "ethernet";
            }
            return "other";
        } catch (RuntimeException e) {
            Log.w(TAG, "no network type", e);
            return "";
        }
    }

    /**
     * mk9-lauta (2026-12-25): the kind of the last end of the game's process that Android knows of ("ok", "memory",
     * "freeze", "crash"; empty: not known), for the choice of this start's graphics settings (mk9_start_guard.cpp).
     */
    public String lastExitKind() {
        String kind = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                ? LastExit.of(this, StartGuard.lastPid(this)) : null;
        return kind != null ? kind : "";
    }

    /** mk9-lauta (2026-12-22): how the game ended since the last start that asked (LastExit): a thread of the game's own. */
    public String lastExits() {
        return Build.VERSION.SDK_INT >= Build.VERSION_CODES.R ? LastExit.read(this) : "";
    }

    /** mk9-lauta (2026-12-26): whether there is a keyboard with letters, plugged or paired (mk9_platform.cpp). */
    public boolean hasKeyboard() {
        return getResources().getConfiguration().keyboard == Configuration.KEYBOARD_QWERTY;
    }

    /**
     * mk9-lauta (2026-12-23): what the camera takes of the screen, which the menu and the touch controls keep clear of
     * (mk9_platform.cpp Cutouts): the left, top, right and bottom of each part, in pixels of the screen as it is turned
     * now. A thread of the game's own.
     */
    public int[] cutouts() {
        try {
            DisplayCutout cutout = getWindowManager().getDefaultDisplay().getCutout();
            if (cutout != null) {
                java.util.List<Rect> rects = cutout.getBoundingRects();
                int[] out = new int[rects.size() * 4];
                for (int i = 0; i < rects.size(); i++) {
                    Rect r = rects.get(i);
                    out[i * 4] = r.left;
                    out[i * 4 + 1] = r.top;
                    out[i * 4 + 2] = r.right;
                    out[i * 4 + 3] = r.bottom;
                }
                return out;
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "no cutouts", e);
        }
        return new int[0];
    }

    /**
     * mk9-lauta (2026-12-23): the game out of the screen (mk9_background.cpp, any thread): what goes on is said in a
     * notification and Android lets it run, for these minutes at most (AwayService).
     */
    public boolean keepRunning(String channel, String title, String text, String minutes) {
        AwayService.keep(this, channel, title, text, Integer.parseInt(minutes));
        return true;
    }

    public boolean stopRunning() {
        AwayService.stop();
        return true;
    }

    /** The room's news for a player out of the screen. */
    public boolean tell(String channel, String title, String text) {
        try {
            AwayService.tell(this, channel, title, text);
            return true;
        } catch (RuntimeException e) {
            Log.w(TAG, "no notification", e);
            return false;
        }
    }

    /**
     * The player made or went into a room: from Android 13 on the system asks whether the game may show notifications.
     * Once: a player who says no is not asked again.
     */
    public boolean askToNotify() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU
                || checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) {
            return true;
        }
        SharedPreferences asked = getSharedPreferences("asked", MODE_PRIVATE);
        if (asked.getBoolean("notifications", false)) {
            return false;
        }
        asked.edit().putBoolean("notifications", true).apply();
        runOnUiThread(() -> requestPermissions(new String[] { Manifest.permission.POST_NOTIFICATIONS },
                REQUEST_NOTIFICATIONS));
        return true;
    }

    /** A page in the browser (the project's, the issues). */
    public boolean openUrl(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            return true;
        } catch (RuntimeException e) {
            Log.e(TAG, "no browser for " + url, e);
            return false;
        }
    }

    /** The game's surface, without the outline Android draws around the focused view once a key or a controller's button
        is pressed (here, a line around the whole screen). */
    @Override
    protected SDLSurface createSDLSurface(Context context) {
        SDLSurface surface = super.createSDLSurface(context);
        surface.setDefaultFocusHighlightEnabled(false);
        return surface;
    }

    // --- until there is a picture ----------------------------------------------------------------------------------
    // mk9-lauta (2026-12-26): the program takes seconds to begin on a slow phone, and a black screen looks like a game
    // that does not open: the logo, and a wheel that turns, over the game's surface.

    private View cover;

    private void putCover() {
        if (cover != null || mLayout == null || isFinishing()) {
            return;
        }
        final float dp = getResources().getDisplayMetrics().density;
        FrameLayout box = new FrameLayout(this);
        box.setBackgroundResource(R.drawable.start);
        ProgressBar wheel = new ProgressBar(this);
        wheel.setIndeterminateTintList(ColorStateList.valueOf(StartActivity.GOLD));
        FrameLayout.LayoutParams at = new FrameLayout.LayoutParams(Math.round(34 * dp), Math.round(34 * dp),
                Gravity.CENTER);
        at.topMargin = Math.round(96 * dp);
        box.addView(wheel, at);
        mLayout.addView(box, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        cover = box;
    }

    /** There is a picture on the surface: the game's first, or that of a window before it (the installer's). */
    public boolean pictureShown() {
        runOnUiThread(() -> {
            if (cover != null) {
                mLayout.removeView(cover);
                cover = null;
            }
        });
        return true;
    }

    /** That window closed: the next picture takes a while. */
    public boolean pictureGone() {
        runOnUiThread(this::putCover);
        return true;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        madeAgain = savedInstanceState != null;
        pickingDisc = madeAgain && savedInstanceState.getBoolean("pickingDisc");
        if (made) {
            // Android made it again in the same process (a change of the phone's that the manifest does not name), where
            // SDL ends the program: another one is started first
            Log.w(TAG, "made again in the same process: the game starts again");
            startInAnotherProcess(new String[0], false);
        }
        made = true;
        StartGuard.begins(this);
        super.onCreate(savedInstanceState);
        setWindowStyle(true);  // without Android's bars from the start (SDL hides them with its first window)
        putCover();
        // an online session's process: the Wi-Fi without its power saving while it runs (no lock elsewhere)
        for (String a : getArguments()) {
            if (a.startsWith("--mk9_net_room=") || a.startsWith("--mk9_net_role=")) {
                lockWifi();
                break;
            }
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        synchronized (this) {
            resumed = true;
        }
        StartGuard.away(this, false);
        AwayService.forgetNews(this);
        restartIfResumed();
    }

    @Override
    protected void onPause() {
        synchronized (this) {
            resumed = false;
        }
        StartGuard.away(this, true);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (wifiLock != null && wifiLock.isHeld()) {
            wifiLock.release();
        }
        final boolean takenApart = !isFinishing() && !isChangingConfigurations();
        super.onDestroy();
        if (takenApart) {
            // Android takes it apart behind another app, to make it again when the player comes back: that will be in
            // another process, since SDL cannot begin twice in one
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }

    private void lockWifi() {
        try {
            WifiManager wifi = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wifi == null) {
                return;
            }
            int mode = Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY
                                                                      : WifiManager.WIFI_MODE_FULL_HIGH_PERF;
            wifiLock = wifi.createWifiLock(mode, "mk9:online");
            wifiLock.setReferenceCounted(false);
            wifiLock.acquire();
            Log.i(TAG, "online session: Wi-Fi low-latency lock held");
        } catch (RuntimeException e) {
            Log.w(TAG, "no Wi-Fi lock", e);
        }
    }
}
