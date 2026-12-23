package com.turismo2vr.app;

import android.Manifest;
import android.app.NativeActivity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.OpenableColumns;
import android.util.Log;
import android.view.WindowManager;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Locale;

/**
 * Quest 3 OpenXR NativeActivity entrypoint for Turismo2VR.
 * Ensures the zero-permission app-scoped external directory exists for gt2_sim.bin,
 * custom_decals, and custom_music, and provides native Quest Files pickers
 * (ACTION_OPEN_DOCUMENT) for importing custom car logos and MP3/WAV tracks.
 */
public class MainActivity extends NativeActivity {
    private static final String TAG = "Turismo2VR";
    public static final String PRIMARY_DISC_SUBPATH = "gt2_sim.bin";
    public static final String FALLBACK_DISC_RELATIVE = "Turismo2VR/gt2_sim.bin";
    private static final int REQ_READ_EXTERNAL_STORAGE = 1001;
    private static final int REQ_PICK_DECAL_IMAGE = 2001;
    private static final int REQ_PICK_MUSIC_FILE = 2002;
    private static final int MAX_DECAL_DIM_PX = 1024;

    static {
        try {
            System.loadLibrary("openxr_loader");
        } catch (UnsatisfiedLinkError ignored) {
            // Loader may be resolved via DT_NEEDED when turismovr loads.
        }
    }

    private String resolvedPrimaryPath = "/sdcard/Android/data/com.turismo2vr.app/files/gt2_sim.bin";
    private String resolvedFallbackPath = "/sdcard/Turismo2VR/gt2_sim.bin";
    private final Object importLock = new Object();
    private String pendingImportedDecalPath = "";
    private String pendingImportedMusicPath = "";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        ensureDiscDirectories();
        maybeRequestFallbackStoragePermission();
        super.onCreate(savedInstanceState);
    }

    public boolean isDemoModeRequested() {
        Intent intent = getIntent();
        return intent != null && intent.getBooleanExtra("demo_mode", false);
    }

    private void ensureDiscDirectories() {
        File extFiles = getExternalFilesDir(null);
        if (extFiles != null) {
            if (!extFiles.exists()) {
                extFiles.mkdirs();
            }
            new File(extFiles, "custom_decals").mkdirs();
            new File(extFiles, "custom_music").mkdirs();
            resolvedPrimaryPath = new File(extFiles, PRIMARY_DISC_SUBPATH).getAbsolutePath();
        }
        File extStorage = Environment.getExternalStorageDirectory();
        if (extStorage != null) {
            resolvedFallbackPath = new File(extStorage, FALLBACK_DISC_RELATIVE).getAbsolutePath();
        }
    }

    private void maybeRequestFallbackStoragePermission() {
        File primary = new File(resolvedPrimaryPath);
        if (primary.exists() && primary.canRead()) {
            return;
        }
        if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
                != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(
                    new String[]{Manifest.permission.READ_EXTERNAL_STORAGE},
                    REQ_READ_EXTERNAL_STORAGE);
        }
    }

    public String getPrimaryDiscPath() {
        return resolvedPrimaryPath;
    }

    public String getFallbackDiscPath() {
        return resolvedFallbackPath;
    }

    public void openCustomDecalPicker() {
        runOnUiThread(() -> {
            try {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                intent.setType("image/*");
                intent.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{
                        "image/png", "image/jpeg", "image/webp", "image/bmp"
                });
                Log.i(TAG, "Starting ACTION_OPEN_DOCUMENT decal picker (req=" + REQ_PICK_DECAL_IMAGE + ")");
                startActivityForResult(intent, REQ_PICK_DECAL_IMAGE);
            } catch (Exception e) {
                Log.w(TAG, "Failed to launch Quest image picker: " + e.getMessage());
            }
        });
    }

    public void openCustomMusicPicker() {
        runOnUiThread(() -> {
            try {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                // Use unrestricted audio/* so Quest Files (DocumentsUI) does not grey out
                // valid WAV/MP3 files indexed as audio/vnd.wave, audio/wave, audio/x-mpeg, etc.;
                // importMusicFileUri validates MP3/WAV container headers and MIME types on import.
                intent.setType("audio/*");
                Log.i(TAG, "Starting ACTION_OPEN_DOCUMENT audio/* picker (req=" + REQ_PICK_MUSIC_FILE + ")");
                startActivityForResult(intent, REQ_PICK_MUSIC_FILE);
            } catch (Exception e) {
                Log.w(TAG, "Failed to launch Quest audio picker: " + e.getMessage());
            }
        });
    }

    public String pollImportedDecalPath() {
        synchronized (importLock) {
            String out = pendingImportedDecalPath;
            pendingImportedDecalPath = "";
            return out;
        }
    }

    public String pollImportedMusicPath() {
        synchronized (importLock) {
            String out = pendingImportedMusicPath;
            pendingImportedMusicPath = "";
            return out;
        }
    }

    private static String pickerLabel(int requestCode) {
        if (requestCode == REQ_PICK_DECAL_IMAGE) {
            return "custom_decal";
        }
        if (requestCode == REQ_PICK_MUSIC_FILE) {
            return "custom_music";
        }
        return "req_" + requestCode;
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQ_PICK_DECAL_IMAGE && requestCode != REQ_PICK_MUSIC_FILE) {
            return;
        }
        final String label = pickerLabel(requestCode);
        if (resultCode == RESULT_CANCELED) {
            Log.i(TAG, "Picker [" + label + "] closed without selection (RESULT_CANCELED)");
            return;
        }
        if (resultCode != RESULT_OK) {
            Log.w(TAG, "Picker [" + label + "] returned non-OK resultCode=" + resultCode);
            return;
        }
        if (data == null || data.getData() == null) {
            Log.w(TAG, "Picker [" + label + "] returned RESULT_OK with null Intent/URI");
            return;
        }
        final Uri uri = data.getData();
        final String mimeType = getContentResolver().getType(uri);
        Log.i(TAG, "Picker [" + label + "] RESULT_OK uri=" + uri + " mime=" + mimeType);
        if (requestCode == REQ_PICK_DECAL_IMAGE) {
            new Thread(() -> importDecalImageUri(uri), "ImportDecalThread").start();
        } else {
            new Thread(() -> importMusicFileUri(uri), "ImportMusicThread").start();
        }
    }

    private String queryDisplayName(Uri uri, String fallbackName) {
        Cursor cursor = null;
        try {
            cursor = getContentResolver().query(
                    uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null);
            if (cursor != null && cursor.moveToFirst()) {
                int idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) {
                    String name = cursor.getString(idx);
                    if (name != null && !name.trim().isEmpty()) {
                        return name.trim();
                    }
                }
            }
        } catch (Exception ignored) {
        } finally {
            if (cursor != null) {
                cursor.close();
            }
        }
        return fallbackName;
    }

    private static String sanitizeStem(String rawName, String fallbackStem) {
        int dot = rawName.lastIndexOf('.');
        String stem = (dot > 0) ? rawName.substring(0, dot) : rawName;
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < stem.length() && sb.length() < 48; ++i) {
            char c = stem.charAt(i);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '_' || c == '-') {
                sb.append(c);
            } else if (c == ' ') {
                sb.append('_');
            }
        }
        return sb.length() > 0 ? sb.toString() : fallbackStem;
    }

    private void importDecalImageUri(Uri uri) {
        File extFiles = getExternalFilesDir(null);
        if (extFiles == null) {
            return;
        }
        File outDir = new File(extFiles, "custom_decals");
        outDir.mkdirs();

        String rawName = queryDisplayName(uri, "custom_logo.png");
        String stem = sanitizeStem(rawName, "custom_logo");
        File outFile = new File(outDir, stem + ".png");

        Bitmap decoded = null;
        Bitmap scaled = null;
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) {
                return;
            }
            decoded = BitmapFactory.decodeStream(in);
            if (decoded == null) {
                Log.w(TAG, "BitmapFactory failed to decode selected decal image");
                return;
            }
            int w = decoded.getWidth();
            int h = decoded.getHeight();
            Bitmap toSave = decoded;
            if (w > MAX_DECAL_DIM_PX || h > MAX_DECAL_DIM_PX) {
                float ratio = Math.min((float) MAX_DECAL_DIM_PX / w, (float) MAX_DECAL_DIM_PX / h);
                int nw = Math.max(1, Math.round(w * ratio));
                int nh = Math.max(1, Math.round(h * ratio));
                scaled = Bitmap.createScaledBitmap(decoded, nw, nh, true);
                toSave = scaled;
            }
            try (FileOutputStream fos = new FileOutputStream(outFile)) {
                if (toSave.compress(Bitmap.CompressFormat.PNG, 95, fos)) {
                    fos.flush();
                    synchronized (importLock) {
                        pendingImportedDecalPath = outFile.getAbsolutePath();
                    }
                    Log.i(TAG, "Imported custom decal PNG: " + outFile.getAbsolutePath());
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "Error importing custom decal image: " + e.getMessage());
        } finally {
            if (scaled != null && scaled != decoded) {
                scaled.recycle();
            }
            if (decoded != null) {
                decoded.recycle();
            }
        }
    }

    private static boolean hasAsciiAt(byte[] buf, int len, int offset, String ascii) {
        if (offset < 0 || offset + ascii.length() > len) {
            return false;
        }
        for (int i = 0; i < ascii.length(); ++i) {
            if ((buf[offset + i] & 0xFF) != (ascii.charAt(i) & 0xFF)) {
                return false;
            }
        }
        return true;
    }

    private static String resolveSupportedMusicExtension(
            String rawDisplayName, String mimeType, byte[] header, int headerLen) {
        // 1. Check container magic bytes first so extensionless MediaStore URIs and mislabeled
        //    MIME types are classified accurately, and unsupported codecs fail with a clear log.
        if (hasAsciiAt(header, headerLen, 0, "RIFF") && hasAsciiAt(header, headerLen, 8, "WAVE")) {
            return ".wav";
        }
        if (hasAsciiAt(header, headerLen, 0, "OggS")
                || hasAsciiAt(header, headerLen, 0, "fLaC")
                || hasAsciiAt(header, headerLen, 4, "ftyp")) {
            return null;
        }
        final boolean hasMp3Header =
                hasAsciiAt(header, headerLen, 0, "ID3")
                || (headerLen >= 2 && (header[0] & 0xFF) == 0xFF && (header[1] & 0xE0) == 0xE0);

        // 2. Check display name extension.
        final String lowerName = rawDisplayName != null
                ? rawDisplayName.toLowerCase(Locale.US)
                : "";
        if (lowerName.endsWith(".wav") || lowerName.endsWith(".wave")) {
            return ".wav";
        }
        if (lowerName.endsWith(".mp3")) {
            return ".mp3";
        }
        if (lowerName.endsWith(".ogg") || lowerName.endsWith(".oga")
                || lowerName.endsWith(".opus") || lowerName.endsWith(".flac")
                || lowerName.endsWith(".m4a") || lowerName.endsWith(".aac")
                || lowerName.endsWith(".mp4")) {
            return null;
        }

        // 3. Fallback to ContentResolver MIME type (handles extensionless MediaStore DISPLAY_NAME).
        final String lowerMime = mimeType != null ? mimeType.toLowerCase(Locale.US) : "";
        if (lowerMime.contains("wav") || lowerMime.contains("wave")) {
            return ".wav";
        }
        if (lowerMime.contains("mpeg") || lowerMime.contains("mp3")) {
            return ".mp3";
        }
        if (lowerMime.contains("ogg") || lowerMime.contains("opus")
                || lowerMime.contains("flac") || lowerMime.contains("mp4")
                || lowerMime.contains("aac") || lowerMime.contains("m4a")) {
            return null;
        }

        // 4. Fallback to detected ID3 / MPEG frame sync magic.
        if (hasMp3Header) {
            return ".mp3";
        }
        return null;
    }

    private void importMusicFileUri(Uri uri) {
        File extFiles = getExternalFilesDir(null);
        if (extFiles == null) {
            Log.w(TAG, "importMusicFileUri aborted: getExternalFilesDir(null) returned null for uri=" + uri);
            return;
        }
        File outDir = new File(extFiles, "custom_music");
        if (!outDir.exists() && !outDir.mkdirs()) {
            Log.w(TAG, "importMusicFileUri warning: mkdirs returned false for " + outDir.getAbsolutePath());
        }

        final String mimeType = getContentResolver().getType(uri);
        final String rawName = queryDisplayName(uri, "");
        final String displayForLog = rawName.isEmpty() ? "(none)" : rawName;

        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) {
                Log.w(TAG, "importMusicFileUri failed: openInputStream returned null for uri=" + uri
                        + " displayName=\"" + displayForLog + "\" mime=" + mimeType);
                return;
            }

            byte[] header = new byte[16];
            int headerLen = 0;
            while (headerLen < header.length) {
                int r = in.read(header, headerLen, header.length - headerLen);
                if (r <= 0) {
                    break;
                }
                headerLen += r;
            }
            if (headerLen == 0) {
                Log.w(TAG, "importMusicFileUri failed: selected audio stream is empty (0 bytes) uri=" + uri
                        + " displayName=\"" + displayForLog + "\" mime=" + mimeType);
                return;
            }

            final String ext = resolveSupportedMusicExtension(rawName, mimeType, header, headerLen);
            if (ext == null) {
                Log.w(TAG, "Rejected unsupported custom audio format (only MP3 and WAV are supported): uri="
                        + uri + " displayName=\"" + displayForLog + "\" mime=" + mimeType);
                return;
            }

            final String stemSource = rawName.isEmpty() ? "custom_track" : rawName;
            final String stem = sanitizeStem(stemSource, "custom_track");
            final File outFile = new File(outDir, stem + ext);

            long totalBytes = 0;
            try (FileOutputStream fos = new FileOutputStream(outFile)) {
                fos.write(header, 0, headerLen);
                totalBytes += headerLen;
                byte[] buf = new byte[16384];
                int n;
                while ((n = in.read(buf)) > 0) {
                    fos.write(buf, 0, n);
                    totalBytes += n;
                }
                fos.flush();
            }

            synchronized (importLock) {
                pendingImportedMusicPath = outFile.getAbsolutePath();
            }
            Log.i(TAG, "Imported custom music file: path=" + outFile.getAbsolutePath()
                    + " displayName=\"" + displayForLog + "\" mime=" + mimeType
                    + " ext=" + ext + " bytes=" + totalBytes);
        } catch (Exception e) {
            Log.w(TAG, "Error importing custom music file (uri=" + uri
                    + " displayName=\"" + displayForLog + "\" mime=" + mimeType + "): " + e.getMessage());
        }
    }
}
