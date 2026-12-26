package site.lauta.mk9;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;

/**
 * The game's logs, read-only, for the apps the player shares them with (LogsActivity): content://<package>.logs/<name>
 * serves files/logs/<name> of the app's folder on the shared storage, and content://<package>.logs/update/<name> the
 * downloaded update (files/update/<name>) for Android's installer (GameActivity.installUpdate). Only plain names in
 * those folders: no paths.
 */
public class LogsProvider extends ContentProvider {
    static File logsFolder(android.content.Context context) {
        File base = context.getExternalFilesDir(null);
        return new File(base != null ? base : context.getFilesDir(), "logs");
    }

    static File updateFolder(android.content.Context context) {
        File base = context.getExternalFilesDir(null);
        return new File(base != null ? base : context.getFilesDir(), "update");
    }

    private File fileFor(Uri uri) throws FileNotFoundException {
        String name = uri.getLastPathSegment();
        if (name == null || name.contains("/") || name.contains("..")) {
            throw new FileNotFoundException("not a log: " + uri);
        }
        java.util.List<String> segments = uri.getPathSegments();
        boolean update = segments.size() == 2 && "update".equals(segments.get(0)) && name.endsWith(".apk");
        if (segments.size() != 1 && !update) {
            throw new FileNotFoundException("not a log: " + uri);
        }
        File file = new File(update ? updateFolder(getContext()) : logsFolder(getContext()), name);
        if (!file.isFile()) {
            throw new FileNotFoundException("no such log: " + name);
        }
        return file;
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        return ParcelFileDescriptor.open(fileFor(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        try {
            File file = fileFor(uri);
            MatrixCursor cursor = new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
            cursor.addRow(new Object[] {file.getName(), file.length()});
            return cursor;
        } catch (FileNotFoundException e) {
            return null;
        }
    }

    @Override
    public String getType(Uri uri) {
        String name = uri.getLastPathSegment();
        if (name != null && name.endsWith(".apk")) {
            return "application/vnd.android.package-archive";
        }
        return name != null && (name.endsWith(".log") || name.endsWith(".txt")) ? "text/plain"
                                                                                : "application/octet-stream";
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        return null;
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        return 0;
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        return 0;
    }
}
