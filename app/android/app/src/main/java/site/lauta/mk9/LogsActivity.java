package site.lauta.mk9;

import android.app.Activity;
import android.content.ClipData;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;

/**
 * "MK9 logs" in the app drawer: shares the newest game logs and the crash or freeze dumps (logs/ in the app's folder)
 * with any app (Discord, WhatsApp, mail), so a tester sends what happened in two taps. Nothing leaves the phone
 * unless the player picks where it goes.
 */
public class LogsActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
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
            } else if ((n.startsWith("crash_") || n.startsWith("hang_")) && f.lastModified() > dayAgo) {
                take = true;
            } else if (n.equals("renderer_start.txt")) {
                take = true;
            }
            if (take) {
                uris.add(new Uri.Builder().scheme("content").authority(authority).appendPath(n).build());
            }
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
