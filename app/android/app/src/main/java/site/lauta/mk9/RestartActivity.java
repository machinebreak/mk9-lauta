package site.lauta.mk9;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;

/**
 * Starts the game again in a new process (GameActivity.restartWith): it runs in its own process (":restart"), ends the
 * game's, then starts the game with its new arguments and ends itself. The PC's games do the same with a new process
 * of their own (an online room's fight starts from a clean game).
 */
public class RestartActivity extends Activity {
    static final String EXTRA_NEXT = "site.lauta.mk9.NEXT";
    static final String EXTRA_PID = "site.lauta.mk9.PID";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        int pid = getIntent().getIntExtra(EXTRA_PID, -1);
        if (pid > 0 && pid != android.os.Process.myPid()) {
            android.os.Process.killProcess(pid);
        }
        Intent next = getIntent().getParcelableExtra(EXTRA_NEXT);
        if (next != null) {
            try {
                startActivity(next);
            } catch (RuntimeException e) {
                Log.e(GameActivity.TAG, "the game could not start again", e);
            }
        }
        finish();
        overridePendingTransition(0, 0);
        Runtime.getRuntime().exit(0);
    }
}
