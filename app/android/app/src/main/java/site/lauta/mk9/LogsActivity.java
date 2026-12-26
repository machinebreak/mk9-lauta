package site.lauta.mk9;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;

/**
 * "MK9 logs" in the app drawer: shares the newest game logs and the crash or freeze dumps (logs/ in the app's folder)
 * with any app (Discord, WhatsApp, mail), so a tester sends what happened in two taps. Nothing leaves the phone
 * unless the player picks where it goes.
 *
 * (2026-12-25) It offers the GPU's test too: a phone whose driver fails cannot get to the game's own menus.
 *
 * (2026-12-26) And the repair of the game's files (mk9_installer.h): a damaged one ends the game where it is needed.
 */
public class LogsActivity extends Activity {
    static final String EXTRA_SHARE = "site.lauta.mk9.SHARE";  // no question: the game asked for the logs

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (getIntent().getBooleanExtra(EXTRA_SHARE, false)) {
            final String result = freshResult();
            if (result == null) {
                share();
                return;
            }
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle(R.string.logs_result)
                    .setMessage(result)
                    .setPositiveButton(R.string.closed_logs, (dialog, which) -> share())
                    .setNegativeButton(R.string.logs_close, (dialog, which) -> finish())
                    .setOnCancelListener(dialog -> finish())
                    .show();
            return;
        }
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(R.string.logs_label)
                .setMessage(R.string.logs_question)
                .setPositiveButton(R.string.closed_logs, (dialog, which) -> share())
                .setNegativeButton(R.string.logs_test, (dialog, which) -> open(StartActivity.testArguments("run")))
                .setNeutralButton(R.string.logs_repair, (dialog, which) -> open("--mk9_repair=true"))
                .setOnCancelListener(dialog -> finish())
                .show();
    }

    /** The game, opened with these arguments, in the place of this window. */
    private void open(String... arguments) {
        startActivity(StartActivity.asTheIcon(this)
                .putExtra(GameActivity.EXTRA_ARGS, arguments)
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK));
        finish();
    }

    /** The newest report of the GPU's test, or null. */
    static File newestReport(Context context) {
        File newest = null;
        File[] files = LogsProvider.logsFolder(context).listFiles();
        if (files != null) {
            for (File f : files) {
                if (f.getName().startsWith("gpu_test_") && f.getName().endsWith(".txt")
                        && (newest == null || f.lastModified() > newest.lastModified())) {
                    newest = f;
                }
            }
        }
        return newest;
    }

    /** What the GPU's test found, if it has just ended: its report up to the second blank line. */
    private String freshResult() {
        File report = newestReport(this);
        if (report == null || System.currentTimeMillis() - report.lastModified() > 60 * 1000) {
            return null;
        }
        StringBuilder text = new StringBuilder();
        try (BufferedReader in = new BufferedReader(new FileReader(report))) {
            int blanks = 0;
            for (String line; (line = in.readLine()) != null; ) {
                if (line.isEmpty() && ++blanks == 2) {
                    break;
                }
                text.append(line).append('\n');
            }
        } catch (IOException e) {
            return null;
        }
        return text.length() == 0 ? null : text.toString().trim();
    }

    private void share() {
        File[] files = LogsProvider.logsFolder(this).listFiles();
        if (files == null || files.length == 0) {
            Toast.makeText(this, R.string.logs_none, Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        Arrays.sort(files, Comparator.comparingLong(File::lastModified).reversed());
        // the two newest game logs, the dumps and crash notes of the last day, the renderer's start notes
        final long dayAgo = System.currentTimeMillis() - 24L * 3600 * 1000;
        int logs = 0;
        ArrayList<Uri> uris = new ArrayList<>();
        String authority = getPackageName() + ".logs";
        for (File f : files) {
            String n = f.getName();
            boolean take = false;
            if (n.startsWith("mk9_") && n.endsWith(".log") && logs < 2) {
                take = true;
                logs++;
            } else if ((n.startsWith("crash_") || n.startsWith("hang_") || n.startsWith("gpu_test_"))
                    && f.lastModified() > dayAgo) {
                take = true;
            } else if (n.equals("renderer_start.txt")) {
                take = true;
            }
            if (take) {
                uris.add(new Uri.Builder().scheme("content").authority(authority).appendPath(n).build());
            }
        }
        if (uris.isEmpty()) {
            Toast.makeText(this, R.string.logs_none, Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        Intent send = new Intent(Intent.ACTION_SEND_MULTIPLE);
        send.setType("*/*");
        send.putParcelableArrayListExtra(Intent.EXTRA_STREAM, uris);
        send.putExtra(Intent.EXTRA_SUBJECT, getString(R.string.logs_subject));
        ClipData clip = ClipData.newRawUri("", uris.get(0));
        for (int i = 1; i < uris.size(); i++) {
            clip.addItem(new ClipData.Item(uris.get(i)));
        }
        send.setClipData(clip);
        send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        startActivity(Intent.createChooser(send, getString(R.string.logs_title)));
        finish();
    }
}
