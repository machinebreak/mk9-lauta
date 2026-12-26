package site.lauta.mk9;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.OutputStream;

/**
 * mk9-lauta (2026-12-25): what the app's icon opens. It opens the game (GameActivity, in a process of its own) and stays
 * below it, black and still. When the game's process ends by itself, Android comes back here: it says so instead of the
 * phone's home screen, and opens the game again, which goes on with other graphics settings where the driver was the
 * cause (mk9_start_guard.h). A game closed by its player closes this too.
 */
public class StartActivity extends Activity {
    static final int GOLD = 0xFFE0B23C;
    private static final int TEXT = 0xFFD8D4CC, MUTED = 0xFF8F8A80;
    private static final int COUNTDOWN_S = 4;
    private static final int RETRIES = 6;  // the ways to use a GPU, and two more
    private static final int TEST_STARTS = 200;  // of the GPU's test: one for each thing that ends its process
    /** The graphics options back as the first start chose them (mk9_start_guard.cpp). */
    static final String RESET_GRAPHICS = "--mk9_reset_graphics=true";

    private final Handler handler = new Handler(Looper.getMainLooper());
    private boolean opened;   // the game was opened from here and has not come back
    private boolean covered;  // and it is over this
    private boolean resumed;
    private int testStarts;
    private long openedAt;
    private int left;  // of the countdown
    private TextView countdown;

    /** This app's start, as its icon in the launcher makes it (.MK9Activity: the name the icons on home screens have). */
    static Intent asTheIcon(Context context) {
        return new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
                .setComponent(new ComponentName(context.getPackageName(), "site.lauta.mk9.MK9Activity"))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
    }

    /** The GPU's test (renut_engine/gpu/render/gpu_self_test.h): "run", or "auto" where nobody is watching. */
    static String[] testArguments(String mode) {
        return new String[] {"--mk9_gpu_test=" + mode};
    }

    /** What the game is opened with. Firebase Test Lab opens an app for its test of the GPU ("game loop") by an action. */
    private String[] arguments() {
        Intent intent = getIntent();
        if ("com.google.intent.action.TEST_LOOP".equals(intent.getAction())) {
            return testArguments("auto");
        }
        boolean fromHistory = (intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) != 0;
        return fromHistory ? null : intent.getStringArrayExtra(GameActivity.EXTRA_ARGS);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (!isTaskRoot()) {
            finish();  // some launchers start it again over the game: what is there comes to the front
            return;
        }
        if (savedInstanceState != null) {
            opened = covered = true;  // this process was ended meanwhile: the game was over it
            openedAt = savedInstanceState.getLong("openedAt");
            return;
        }
        open(arguments());
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putLong("openedAt", openedAt);
    }

    private void open(String[] args) {
        handler.removeCallbacksAndMessages(null);
        getWindow().setBackgroundDrawableResource(R.drawable.start);  // the logo, as GameActivity's (which covers it)
        setContentView(new View(this));
        countdown = null;
        StartGuard.launched(this);
        Intent game = new Intent(this, GameActivity.class).addFlags(Intent.FLAG_ACTIVITY_NO_ANIMATION);
        if (args != null) {
            game.putExtra(GameActivity.EXTRA_ARGS, args);
        }
        opened = true;
        covered = false;
        openedAt = System.currentTimeMillis();
        try {
            startActivity(game);
            overridePendingTransition(0, 0);
        } catch (RuntimeException e) {
            Log.e(GameActivity.TAG, "the game could not be opened", e);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (opened) {
            // back here: the game's activity is gone. (Not covered yet: it is on its way; if it never comes, the same)
            handler.postDelayed(() -> look(0), covered ? 250 : 10000);
        }
    }

    @Override
    protected void onPause() {
        resumed = false;
        covered |= opened;
        handler.removeCallbacksAndMessages(null);
        super.onPause();
    }

    @Override
    protected void onStop() {
        getWindow().setBackgroundDrawableResource(android.R.color.black);  // behind the game: black once it is gone
        super.onStop();
    }

    /** Test Lab names a file of its own for what a game loop has to say. */
    private void giveReport() {
        Intent intent = getIntent();
        Uri to = "com.google.intent.action.TEST_LOOP".equals(intent.getAction()) ? intent.getData() : null;
        File report = to == null ? null : LogsActivity.newestReport(this);
        if (report == null) {
            return;
        }
        try (FileInputStream in = new FileInputStream(report); OutputStream out = getContentResolver().openOutputStream(to)) {
            byte[] block = new byte[65536];
            for (int n; out != null && (n = in.read(block)) > 0; ) {
                out.write(block, 0, n);
            }
        } catch (IOException | RuntimeException e) {
            Log.w(GameActivity.TAG, "the test's report could not be given", e);
        }
    }

    /** The game's activity is gone. Android takes a moment to write down how its process ended. */
    private void look(int tries) {
        if (!resumed || isFinishing()) {
            return;
        }
        if (StartGuard.testing(this) && ++testStarts < TEST_STARTS) {
            open(arguments());
            return;
        }
        giveReport();
        if (!StartGuard.failed(this)) {
            finish();
            overridePendingTransition(0, 0);
            return;
        }
        String kind = "";
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            kind = LastExit.since(this, openedAt);
            if (kind == null) {
                if (tries < 8) {
                    handler.postDelayed(() -> look(tries + 1), 250);
                    return;
                }
                kind = "";
            }
        }
        opened = false;
        if (kind.equals("ok")) {
            finish();
            return;
        }
        Log.w(GameActivity.TAG, "the game closed by itself (" + (kind.isEmpty() ? "not known why" : kind) + ")");
        show(kind);
    }

    // --- the screen ------------------------------------------------------------------------------------------------

    private void show(String kind) {
        final boolean memory = kind.equals("memory");
        final int failures = StartGuard.failures(this) + 1;
        final boolean again = !memory && failures < RETRIES;
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setGravity(Gravity.CENTER);
        column.setBackgroundColor(Color.BLACK);
        final int side = dp(48);
        column.setPadding(side, dp(16), side, dp(16));

        TextView title = text(R.string.closed_title, 26, GOLD);
        title.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        title.setAllCaps(true);
        column.addView(title);
        column.addView(text(memory ? R.string.closed_memory : again ? R.string.closed_graphics : R.string.closed_often,
                16, TEXT));
        countdown = text(R.string.closed_title, 16, MUTED);
        countdown.setText("");
        column.addView(countdown);

        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.setPadding(0, dp(20), 0, 0);
        Button open = button(R.string.closed_open, () -> open(null));
        row.addView(open);
        row.addView(button(R.string.closed_logs, () -> {
            stopCountdown();
            startActivity(new Intent(this, LogsActivity.class));  // (which asks: these logs, or the GPU's test)
        }));
        column.addView(row);
        row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.setPadding(0, dp(12), 0, 0);
        if (!memory) {
            row.addView(button(R.string.logs_reset, () -> open(new String[] {RESET_GRAPHICS})));
        }
        row.addView(button(R.string.closed_leave, this::finish));
        column.addView(row);
        setContentView(column);
        open.requestFocus();
        if (again) {
            left = COUNTDOWN_S;
            count();
        }
    }

    private void count() {
        if (left <= 0) {
            open(null);
            return;
        }
        countdown.setText(getString(R.string.closed_countdown, left));
        --left;
        handler.postDelayed(this::count, 1000);
    }

    private void stopCountdown() {
        handler.removeCallbacksAndMessages(null);
        if (countdown != null) {
            countdown.setText("");
        }
    }

    // a touch, or a button of a controller, gives the player the time to read and to choose
    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (countdown != null && event.getActionMasked() == MotionEvent.ACTION_DOWN) {
            stopCountdown();
        }
        return super.dispatchTouchEvent(event);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (countdown != null && event.getAction() == KeyEvent.ACTION_DOWN) {
            stopCountdown();
        }
        return super.dispatchKeyEvent(event);
    }

    private TextView text(int string, int size, int color) {
        TextView view = new TextView(this);
        view.setText(string);
        view.setTextSize(size);
        view.setTextColor(color);
        view.setGravity(Gravity.CENTER);
        view.setPadding(0, dp(6), 0, dp(6));
        view.setMaxWidth(dp(560));
        return view;
    }

    private Button button(int string, Runnable pressed) {
        Button view = new Button(this);
        view.setText(string);
        view.setTextSize(15);
        view.setAllCaps(false);
        view.setTextColor(new ColorStateList(
                new int[][] {{android.R.attr.state_pressed}, {android.R.attr.state_focused}, {}},
                new int[] {Color.BLACK, Color.BLACK, GOLD}));
        StateListDrawable back = new StateListDrawable();
        back.addState(new int[] {android.R.attr.state_pressed}, box(GOLD));
        back.addState(new int[] {android.R.attr.state_focused}, box(GOLD));
        back.addState(new int[] {}, box(0xFF17140E));
        view.setBackground(back);
        view.setPadding(dp(20), dp(10), dp(20), dp(10));
        view.setOnClickListener(v -> pressed.run());
        LinearLayout.LayoutParams at = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(48));
        at.setMargins(dp(8), 0, dp(8), 0);
        view.setLayoutParams(at);
        return view;
    }

    private GradientDrawable box(int fill) {
        GradientDrawable box = new GradientDrawable();
        box.setColor(fill);
        box.setStroke(dp(1), GOLD);
        box.setCornerRadius(dp(2));
        return box;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
