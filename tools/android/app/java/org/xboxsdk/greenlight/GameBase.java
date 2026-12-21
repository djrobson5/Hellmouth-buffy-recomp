package org.xboxsdk.greenlight;

import android.app.ActivityManager;
import android.content.ComponentName;
import android.content.Intent;
import android.content.UriPermission;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.system.Os;
import android.util.DisplayMetrics;
import android.util.Log;
import android.util.TypedValue;
import android.graphics.Color;
import android.graphics.Typeface;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

import org.libsdl.app.SDLActivity;

/**
 * The game's activity. There are two of it (GameA in process :a, GameB in process :b), because a level load is a fresh start of the whole
 * program and a process can't exec itself on Android: the running one starts the other (relaunch, called from native code in main.cpp's
 * RelaunchAndroid) with its arguments as Intent extras, and ends. getArguments gives SDL_main the extras, so the next one's argv is the
 * last one's.
 */
public abstract class GameBase extends SDLActivity {
    private static final String TAG = "Hellmouth";

    @Override
    protected void onCreate(Bundle state) {
        readEnvFile();  // before SDL loads libmain.so: some of its settings are read as the library loads
        unpackCompilerData();  // before the game starts: its first start builds with what is unpacked here
        // the first start takes minutes with nobody touching the screen: it must not sleep (a stopped app's compilers are frozen)
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        logPersistedPermissions("start of " + getClass().getSimpleName());
        super.onCreate(state);
        hideSystemBars();
        Bitmap logo = loadLogo();
        if (logo != null) showLogoInRecents(logo);
    }

    // ---- the game's logo ---------------------------------------------------------------------------------------------------------------
    // The APK holds no game art (the launcher's icon is a plain H). The first start makes the game's logo from the player's disc and writes it as
    // Buffy.png (256x256, RGBA) in the app's data folder, which is getExternalFilesDir(null): SDL_GetAndroidExternalStoragePath, the folder native
    // code takes as its data folder (sdk/host/main.cpp). Once it exists, it is the game's picture in the recent apps, and a home-screen shortcut
    // (offered once) carries it. The app drawer's icon stays the H: Android does not change it after the install.
    private static final String LOGO_FILE = "Buffy.png";
    private static final String SHORTCUT_ID = "game";
    private static final String SHORTCUT_MARKER = "home-shortcut.offered";
    private static final String HINT_MARKER = "home-shortcut.hinted";
    private static boolean offeredHere;  // per process: this one asked to pin the shortcut (the system's dialog returns to onResume)
    private static boolean offerScheduled;  // per process: the first onResume of it posts the offer, no other does
    private final Handler uiHandler = new Handler(Looper.getMainLooper());
    private boolean resumed;

    /** The logo, or null if there is none yet (the first start has not made it) or it does not decode. */
    private Bitmap loadLogo() {
        try {
            File dir = getExternalFilesDir(null);
            File f = dir == null ? null : new File(dir, LOGO_FILE);
            if (f == null || !f.isFile()) return null;
            return BitmapFactory.decodeFile(f.getPath());
        } catch (Exception e) {
            Log.w(TAG, "logo: could not be read: " + e);
            return null;
        }
    }

    private String appLabel() {
        return getApplicationInfo().loadLabel(getPackageManager()).toString();
    }

    /** The recent apps' card shows the logo and the app's name. (TaskDescription.Builder, API 33, takes only a drawable resource: the bitmap's
     *  constructor, deprecated since 33 but still working, is the only way to give it a picture made at run time; API 37 adds setIcon(Icon).) */
    @SuppressWarnings("deprecation")
    private void showLogoInRecents(Bitmap logo) {
        try {
            setTaskDescription(new ActivityManager.TaskDescription(appLabel(), logo));
        } catch (Exception e) {
            Log.w(TAG, "logo: the recent apps' picture could not be set: " + e);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (offeredHere) {  // back from the system's "add to home screen" dialog: if the shortcut is on the home screen now, say the H can go
            uiHandler.postDelayed(new Runnable() {
                @Override
                public void run() {
                    hintIfPinned();
                }
            }, 500);
        }
        if (!offerScheduled) {
            offerScheduled = true;
            uiHandler.postDelayed(new Runnable() {
                @Override
                public void run() {
                    offerShortcut();
                }
            }, 2000);
        }
    }

    @Override
    protected void onPause() {
        resumed = false;
        super.onPause();
    }

    /** Offers once per install to pin a home-screen shortcut with the game's logo. Only when the player is looking at the app and the first start's
     *  progress view is not showing (the system's dialog would come over a build that takes minutes), and the logo exists. The marker is written
     *  when the request is made, whatever the answer: the player is asked once and never again. */
    private void offerShortcut() {
        try {
            if (!resumed || progressShown) {
                Log.i(TAG, "shortcut: not offered now (" + (!resumed ? "the app is not in front" : "the first start's progress view is showing") + ")");
                return;
            }
            Bitmap logo = loadLogo();
            if (logo == null) {
                Log.i(TAG, "shortcut: no logo yet (" + LOGO_FILE + " is not made or does not decode)");
                return;
            }
            showLogoInRecents(logo);
            ShortcutManager manager = getSystemService(ShortcutManager.class);
            if (manager == null || !manager.isRequestPinShortcutSupported()) {
                Log.i(TAG, "shortcut: not supported by this launcher");
                return;
            }
            for (ShortcutInfo pinned : manager.getPinnedShortcuts()) {
                if (SHORTCUT_ID.equals(pinned.getId())) {
                    Log.i(TAG, "shortcut: already pinned");
                    hintIfPinned();
                    return;
                }
            }
            File marker = new File(getFilesDir(), SHORTCUT_MARKER);
            if (marker.exists()) {
                Log.i(TAG, "shortcut: already offered once");
                return;
            }
            try (OutputStream o = new FileOutputStream(marker)) {  // before the request: if it can't be written, the player would be asked at every start
                o.write('1');
            }
            Intent intent = new Intent(Intent.ACTION_MAIN);
            intent.setComponent(new ComponentName(this, GameShortcut.class));
            String label = appLabel();
            ShortcutInfo info = new ShortcutInfo.Builder(this, SHORTCUT_ID)
                    .setShortLabel(label)
                    .setLongLabel(label)
                    .setIcon(shortcutIcon(logo))
                    .setIntent(intent)
                    .build();
            boolean ok = manager.requestPinShortcut(info, null);
            offeredHere = ok;
            Log.i(TAG, "shortcut: offered (the request was " + (ok ? "made" : "refused by the launcher") + ")");
        } catch (Exception e) {
            Log.w(TAG, "shortcut: error: " + e);
        }
    }

    /** Once the shortcut is on the home screen, tells the player once that the launcher's plain H can go: an app can't remove a home-screen
     *  icon itself (Android took that away in 8), and hiding the app's launcher entry would take the shortcut and the way into the app with it.
     *  A toast, so the game is not stopped for it. The marker is written first: told once, never again. */
    private void hintIfPinned() {
        try {
            if (!resumed) return;
            File marker = new File(getFilesDir(), HINT_MARKER);
            if (marker.exists()) return;
            ShortcutManager manager = getSystemService(ShortcutManager.class);
            if (manager == null) return;
            boolean pinned = false;
            for (ShortcutInfo s : manager.getPinnedShortcuts()) pinned |= SHORTCUT_ID.equals(s.getId());
            if (!pinned) {
                Log.i(TAG, "shortcut: not on the home screen (the player said no, or the launcher has not added it yet)");
                return;
            }
            try (OutputStream o = new FileOutputStream(marker)) {
                o.write('1');
            }
            // short: Android 12 and later cut a toast's text at two lines
            Toast.makeText(this, "Shortcut added. You can remove the plain H icon: hold it, then Remove.", Toast.LENGTH_LONG).show();
            Log.i(TAG, "shortcut: on the home screen; told the player the H can go");
        } catch (Exception e) {
            Log.w(TAG, "shortcut: the hint could not be shown: " + e);
        }
    }

    /** An adaptive icon is 108 dp, of which the middle 72 dp show: 432 px here, with the logo at 288 px in the middle, on the mean colour of the
     *  logo's outer 4 px (the colour of its edge, so that the mask shows no seam; alpha weighs the mean, and the result is opaque). */
    private static Icon shortcutIcon(Bitmap logo) {
        final int size = 432, inner = 288, edge = 4;
        int w = logo.getWidth(), h = logo.getHeight();
        int[] px = new int[w * h];
        logo.getPixels(px, 0, w, 0, 0, w, h);
        long a = 0, r = 0, g = 0, b = 0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                if (x >= edge && x < w - edge && y >= edge && y < h - edge) continue;
                int c = px[y * w + x];
                int alpha = c >>> 24;
                a += alpha;
                r += alpha * ((c >> 16) & 255);
                g += alpha * ((c >> 8) & 255);
                b += alpha * (c & 255);
            }
        }
        int fill = a == 0 ? Color.BLACK : Color.rgb((int) (r / a), (int) (g / a), (int) (b / a));
        Bitmap out = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(out);
        canvas.drawColor(fill);
        Paint paint = new Paint();
        paint.setFilterBitmap(true);
        float from = (size - inner) / 2f;
        canvas.drawBitmap(logo, null, new RectF(from, from, from + inner, from + inner), paint);
        return Icon.createWithAdaptiveBitmap(out);
    }

    /** The disc image is the player's file, chosen once in the system's file picker (SDL's showFileDialog, ACTION_OPEN_DOCUMENT) and read where
     *  it is: the picker's grant has to outlive this process, as a level load (relaunch) and the next launch are new ones, and a reboot. SDL
     *  hands native code the URI and never asks for that, so it is taken here, before SDL passes the result on (and the game opens the file). */
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        Uri uri = resultCode == RESULT_OK && data != null ? data.getData() : null;
        if (uri != null && "content".equals(uri.getScheme())) {
            int granted = data.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION;
            Log.i(TAG, "disc: picked " + uri + " (result flags 0x" + Integer.toHexString(data.getFlags()) + ")");
            try {
                getContentResolver().takePersistableUriPermission(uri, granted != 0 ? granted : Intent.FLAG_GRANT_READ_URI_PERMISSION);
                Log.i(TAG, "disc: persisted read permission for " + uri);
            } catch (Exception e) {
                // the file works in this process only: openDisc refuses it, as a level load would lose it
                Log.w(TAG, "disc: could not persist the permission for " + uri + ": " + e);
            }
            logPersistedPermissions("after the pick");
        } else {
            Log.i(TAG, "disc: the picker returned no file (result " + resultCode + ")");
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    private void logPersistedPermissions(String when) {
        try {
            List<UriPermission> list = getContentResolver().getPersistedUriPermissions();
            Log.i(TAG, "persisted permissions (" + when + "): " + list.size());
            for (UriPermission p : list)
                Log.i(TAG, "persisted permission: " + p.getUri() + (p.isReadPermission() ? " read" : "") + (p.isWritePermission() ? " write" : "")
                        + " since " + p.getPersistedTime());
        } catch (Exception e) {
            Log.w(TAG, "persisted permissions could not be listed: " + e);
        }
    }

    /** Called from native code (ReleasePickedDisc in main.cpp): a picked file that won't be used (refused, or kept and no longer working) gives
     *  its persisted permission back, as an app may keep only so many. */
    public void forgetDisc(String text) {
        try {
            getContentResolver().releasePersistableUriPermission(Uri.parse(text), Intent.FLAG_GRANT_READ_URI_PERMISSION);
            Log.i(TAG, "disc: released the permission for " + text);
        } catch (Exception e) {
            Log.i(TAG, "disc: no permission to release for " + text + ": " + e);
        }
        logPersistedPermissions("after a release");
    }

    /** Called from native code (KeepOnlyPickedDisc in main.cpp) once the file the player picked has been checked and is kept: it gives back every
     *  other persisted permission this app holds. The same file can come back under another URI on another pick (raw:/storage/... or msf:<id>), so a
     *  kept URI is not the file's identity, and the grants of earlier picks would pile up toward the 128 an app may keep. The app reads one file.
     *  Nothing is released unless the kept URI itself holds a persisted read permission: with it missing (or an empty string), the app would be left
     *  with no way to read the disc after this process. */
    public void forgetOtherDiscs(String keep) {
        if (keep == null || keep.isEmpty()) {
            Log.w(TAG, "disc: no URI to keep: nothing is released");
            return;
        }
        try {
            Uri kept = Uri.parse(keep);
            List<UriPermission> held = getContentResolver().getPersistedUriPermissions();
            boolean found = false;
            for (UriPermission p : held) found = found || (p.getUri().equals(kept) && p.isReadPermission());
            if (!found) {
                Log.w(TAG, "disc: " + keep + " has no persisted read permission: nothing is released (the others may be all there is)");
                logPersistedPermissions("after refusing to release");
                return;
            }
            int released = 0;
            for (UriPermission p : held) {
                if (p.getUri().equals(kept)) continue;
                try {
                    getContentResolver().releasePersistableUriPermission(p.getUri(), Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
                    released++;
                } catch (Exception e) {
                    Log.w(TAG, "disc: could not release the permission for " + p.getUri() + ": " + e);
                }
            }
            Log.i(TAG, "disc: kept " + keep + ", released " + released + " other permission(s)");
        } catch (Exception e) {
            Log.w(TAG, "disc: the other permissions could not be released: " + e);
        }
        logPersistedPermissions("after keeping the pick");
    }

    /** Called from native code (OpenPickedDisc in main.cpp): the descriptor of the disc image the player chose, opened for reading, or -1. The
     *  caller owns it (detached). Refused without a persisted permission: a file that only this process can read would be gone at the first level load. */
    public int openDisc(String text) {
        try {
            Uri uri = Uri.parse(text);
            boolean kept = false;
            for (UriPermission p : getContentResolver().getPersistedUriPermissions())
                kept = kept || (p.getUri().equals(uri) && p.isReadPermission());
            if (!kept) {
                Log.w(TAG, "disc: no persisted read permission for " + text + ": it would not outlive this process");
                return -1;
            }
            ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
            if (pfd == null) {
                Log.w(TAG, "disc: the provider gave no file for " + text);
                return -1;
            }
            Log.i(TAG, "disc: opened " + text + " for reading");
            return pfd.detachFd();
        } catch (Exception e) {
            Log.w(TAG, "disc: " + text + " could not be opened: " + e);
            return -1;
        }
    }

    /** What the first start's compiler reads besides its programs (the programs are the lib*.so files of the native library folder): the headers,
     *  the C library's link stubs, the list of overrides, the names and the layout of the XDK. They are the APK's assets (assets/compiler), and
     *  they are unpacked into getFilesDir()/compiler, which native code names as the app folder (AppFolder() in main.cpp). Unpacked again only
     *  when the APK has changed: compiler.stamp holds the time the package was last updated (an install -r changes it, and versionCode doesn't),
     *  and is written last, after the folder is in place. Nothing of the player's disc is in the assets. */
    private void unpackCompilerData() {
        long began = SystemClock.elapsedRealtime();
        File files = getFilesDir();
        File root = new File(files, "compiler");
        File stamp = new File(files, "compiler.stamp");
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            String want = info.lastUpdateTime + " " + info.versionName;
            if (root.isDirectory() && stamp.isFile() && want.equals(readText(stamp))) {
                Log.i(TAG, "compiler data: current in " + root + " (" + want + ")");
                return;
            }
            Log.i(TAG, "compiler data: unpacking the assets into " + root + " (APK " + want + ")");
            stamp.delete();
            File fresh = new File(files, "compiler.new");
            deleteTree(fresh);
            long[] count = new long[2];
            copyAssets("compiler", fresh, count);
            deleteTree(root);
            if (!fresh.renameTo(root)) throw new java.io.IOException("cannot rename " + fresh + " to " + root);
            try (OutputStream o = new FileOutputStream(stamp)) {
                o.write(want.getBytes("UTF-8"));
            }
            Log.i(TAG, "compiler data: unpacked " + count[0] + " files, " + count[1] + " bytes in " + (SystemClock.elapsedRealtime() - began) + " ms");
        } catch (Exception e) {
            // the first start then says what is missing (Blocker: "The app is incomplete")
            Log.e(TAG, "compiler data: could not be unpacked: " + e);
        }
    }

    private static String readText(File f) throws java.io.IOException {
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            String line = r.readLine();
            return line == null ? "" : line;
        }
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }

    /** Copies assets/<path> (a file, or a folder and all it holds; AssetManager.list is empty for a file) to dest; count: files, bytes. */
    private void copyAssets(String path, File dest, long[] count) throws java.io.IOException {
        String[] kids = getAssets().list(path);
        if (kids != null && kids.length > 0) {
            if (!dest.mkdirs() && !dest.isDirectory()) throw new java.io.IOException("cannot make " + dest);
            for (String k : kids) copyAssets(path + "/" + k, new File(dest, k), count);
            return;
        }
        try (InputStream in = getAssets().open(path); OutputStream out = new FileOutputStream(dest)) {
            byte[] buffer = new byte[64 * 1024];
            for (int n; (n = in.read(buffer)) > 0;) {
                out.write(buffer, 0, n);
                count[1] += n;
            }
        }
        count[0]++;
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) hideSystemBars();
    }

    /** An app starts with no environment of its own: env.txt in the data folder gives it one (NAME=value a line, # for a comment), for
     *  the diagnostics the other hosts take from the shell (XBE_PERF and the like). Each level's process reads it again. Only a debuggable build
     *  (package_android.sh --debug-key --debuggable) reads it: the folder can be written by the player's file manager and by adb, and a release
     *  must not take its environment (the library path, the game's own switches) from a file. A line that does not parse is skipped, and the lines after it are still read. */
    private void readEnvFile() {
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
        File dir = getExternalFilesDir(null);
        if (dir == null) return;
        File f = new File(dir, "env.txt");
        if (!f.isFile()) return;
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            for (String line; (line = r.readLine()) != null;) {
                line = line.trim();
                int eq = line.indexOf('=');
                if (line.isEmpty() || line.startsWith("#") || eq <= 0) continue;
                try {
                    Os.setenv(line.substring(0, eq).trim(), line.substring(eq + 1).trim(), true);
                    Log.i(TAG, "env.txt: " + line);
                } catch (Exception e) {
                    Log.w(TAG, "env.txt: skipped the line \"" + line + "\": " + e);
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "env.txt could not be read: " + e);
        }
    }

    /** The whole screen is the game's: no status or navigation bar (a swipe from the edge shows them for a moment), and the picture
     *  is laid out under where they were, so the surface is the display's size and nothing of the picture is under a bar. */
    private void hideSystemBars() {
        Window window = getWindow();
        WindowManager.LayoutParams lp = window.getAttributes();
        lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        window.setAttributes(lp);
        window.setDecorFitsSystemWindows(false);
        WindowInsetsController c = window.getInsetsController();
        if (c != null) {
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    // ---- the first start's progress view -----------------------------------------------------------------------------------------------
    // The first start takes minutes, and the game's window does not exist yet: this is what the player sees meanwhile. Native code (host_android.cpp,
    // the Android side of host::Progress*) calls progressOpen, progressShow, progressCloseRequested and progressClose on its own thread, and the views
    // are only touched on the UI thread (runOnUiThread). The view is laid over the SDL surface (SDLActivity's mLayout). Back, and the Stop button,
    // do not leave the app while it shows: they only ask (progressCloseRequested, read once by native code, which then asks the player whether to
    // stop). Home is Android's: it freezes the app, so the build waits, and carries on when the player comes back.
    private volatile boolean progressShown;
    private final AtomicBoolean progressStopAsked = new AtomicBoolean();
    private FrameLayout progressRoot;
    private TextView progressHeading, progressStage, progressPercent, progressLeft;
    private ProgressBar progressBar;

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private TextView progressText(float sp, int color, int gravity, boolean bold) {
        TextView t = new TextView(this);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        t.setGravity(gravity);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    /** Called from native code: shows the view (the heading is the title until progressShow gives the first one). Returns at once. */
    public void progressOpen(final String title) {
        progressShown = true;
        progressStopAsked.set(false);
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (!progressShown || progressRoot != null || mLayout == null) return;
                DisplayMetrics dm = getResources().getDisplayMetrics();
                int width = Math.min((int) (dm.widthPixels * 0.8f), dp(720));
                progressRoot = new FrameLayout(GameBase.this);
                progressRoot.setBackgroundColor(Color.rgb(16, 16, 20));  // covers the surface: nothing of it shows through
                progressRoot.setClickable(true);                          // touches stop here, not at the game's surface
                LinearLayout column = new LinearLayout(GameBase.this);
                column.setOrientation(LinearLayout.VERTICAL);
                column.setGravity(Gravity.CENTER_HORIZONTAL);
                progressHeading = progressText(26, Color.WHITE, Gravity.CENTER, true);
                progressHeading.setText(title);
                progressStage = progressText(20, Color.rgb(200, 200, 208), Gravity.CENTER, false);
                progressBar = new ProgressBar(GameBase.this, null, android.R.attr.progressBarStyleHorizontal);
                progressBar.setMax(1000);
                LinearLayout row = new LinearLayout(GameBase.this);
                row.setOrientation(LinearLayout.HORIZONTAL);
                progressPercent = progressText(22, Color.WHITE, Gravity.START, true);
                progressLeft = progressText(20, Color.rgb(200, 200, 208), Gravity.END, false);
                row.addView(progressPercent, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
                row.addView(progressLeft, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 2f));
                Button stop = new Button(GameBase.this);
                stop.setText("Stop");
                stop.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
                stop.setOnClickListener(new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        progressStopAsked.set(true);
                    }
                });
                column.addView(progressHeading, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
                LinearLayout.LayoutParams gap = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                gap.topMargin = dp(16);
                column.addView(progressStage, gap);
                LinearLayout.LayoutParams barParams = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(20));
                barParams.topMargin = dp(24);
                column.addView(progressBar, barParams);
                LinearLayout.LayoutParams rowParams = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rowParams.topMargin = dp(12);
                column.addView(row, rowParams);
                LinearLayout.LayoutParams stopParams = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                stopParams.topMargin = dp(32);
                column.addView(stop, stopParams);
                progressRoot.addView(column, new FrameLayout.LayoutParams(width, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
                mLayout.addView(progressRoot, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
                Log.i(TAG, "first start: the progress view is open");
            }
        });
    }

    /** Called from native code when the text or the whole percent has changed: fraction is 0 to 1. */
    public void progressShow(final String heading, final String stage, final double fraction, final String timeLeft) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (progressRoot == null) return;
                double f = fraction < 0 ? 0 : fraction > 1 ? 1 : fraction;
                progressHeading.setText(heading);
                progressStage.setText(stage);
                progressBar.setProgress((int) (f * 1000));
                progressPercent.setText(((int) (f * 100)) + "%");
                progressLeft.setText(timeLeft);
            }
        });
    }

    /** Called from native code: true once after the player pressed Back or Stop (the question whether to stop is native code's to ask). */
    public boolean progressCloseRequested() {
        return progressStopAsked.getAndSet(false);
    }

    /** Called from native code: the view goes, and the SDL surface gets the focus back (its key listener is what feeds the game its keys). */
    public void progressClose() {
        progressShown = false;
        progressStopAsked.set(false);
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (progressRoot != null && mLayout != null) mLayout.removeView(progressRoot);
                progressRoot = null;
                progressHeading = progressStage = progressPercent = progressLeft = null;
                progressBar = null;
                if (mSurface != null) mSurface.requestFocus();
                Log.i(TAG, "first start: the progress view is closed");
            }
        });
    }

    // Back is no way out while the progress view shows: the activity keeps running, and native code asks whether to stop. SDL has three ways
    // to it: the key (dispatchKeyEvent, before the surface's listener sees it), onBackPressed, and SDL_AndroidBackButton (superOnBackPressed).
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // a pad's B is Back on a handheld, but SDL's pad code consumes it before a Back could be made of it: it is taken here
        final int key = event.getKeyCode();
        if (progressShown && (key == KeyEvent.KEYCODE_BACK || key == KeyEvent.KEYCODE_BUTTON_B)) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) progressStopAsked.set(true);
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed() {
        if (progressShown) {
            progressStopAsked.set(true);
            return;
        }
        super.onBackPressed();
    }

    @Override
    public void superOnBackPressed() {
        if (progressShown) {
            progressStopAsked.set(true);
            return;
        }
        super.superOnBackPressed();
    }

    @Override
    protected void onDestroy() {
        progressShown = false;
        uiHandler.removeCallbacksAndMessages(null);
        super.onDestroy();
        // SDL_main has returned (the player said Stop, or the game ended its run) and the activity is gone: the process goes too. If it stayed, the
        // next launch would find mSDLMainFinished set and SDLActivity.onCreate would System.exit(0) at once, and the player would have to tap twice.
        if (mSDLMainFinished && isFinishing()) {
            Log.i(TAG, "SDL main() has finished: the process ends with its activity");
            System.exit(0);
        }
    }

    // The arguments of a start are SDL_main's argv (--game, --data, --log...). GameA is exported (it is the launcher's), so any app can start it with
    // an "args" extra: the extra counts only if it comes from this app's own relaunch. relaunch writes a random token to a file in the app's private
    // folder (getFilesDir, which no other app can read) and puts the same token in the Intent; getArguments takes the "args" only when the Intent's
    // token is the file's, and deletes the file, so a token is good once. A start from the launcher has no token, and gets no arguments.
    private static final String TOKEN_FILE = "relaunch.token";
    private String[] arguments;

    @Override
    protected synchronized String[] getArguments() {
        if (arguments == null) arguments = readArguments();
        return arguments;
    }

    private String[] readArguments() {
        Intent intent = getIntent();
        String[] none = new String[0];
        File file = new File(getFilesDir(), TOKEN_FILE);
        try {
            String given = intent.getStringExtra("token");
            String[] args = intent.getStringArrayExtra("args");
            if (given == null && args == null) return none;  // the launcher's start
            String want = file.isFile() ? readText(file) : "";
            if (given == null || want.isEmpty() || args == null
                    || !MessageDigest.isEqual(given.getBytes("UTF-8"), want.getBytes("UTF-8"))) {
                Log.w(TAG, "arguments: the Intent's token is not this app's own relaunch's: its arguments are ignored");
                return none;
            }
            file.delete();  // once
            return args;
        } catch (Exception e) {
            // (an Intent from another app can carry extras of any type: getStringExtra and getStringArrayExtra then fail)
            Log.w(TAG, "arguments: the Intent's extras could not be read: " + e);
            return none;
        }
    }

    /** Called from native code, on a game thread. Starts the other activity (a new process) in a cleared task, which finishes this one. */
    public void relaunch(String[] args) {
        Class<?> next = (this instanceof GameA) ? GameB.class : GameA.class;
        File file = new File(getFilesDir(), TOKEN_FILE);
        byte[] raw = new byte[16];
        new SecureRandom().nextBytes(raw);
        StringBuilder token = new StringBuilder();
        for (byte b : raw) token.append(String.format("%02x", b));
        try (OutputStream o = new FileOutputStream(file)) {  // written before the start: the other process reads it as it starts
            o.write(token.toString().getBytes("UTF-8"));
        } catch (Exception e) {
            Log.e(TAG, "relaunch: could not write the token: " + e);
            file.delete();
            throw new RuntimeException("relaunch: no token, so the next start would have no arguments", e);  // native code logs it and carries on
        }
        Intent intent = new Intent(this, next);
        intent.putExtra("args", args);
        intent.putExtra("token", token.toString());
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION);
        Log.i(TAG, "relaunch: " + getClass().getSimpleName() + " starts " + next.getSimpleName() + " with " + args.length + " arguments");
        try {
            startActivity(intent);
        } catch (RuntimeException e) {
            file.delete();
            throw e;
        }
        overridePendingTransition(0, 0);
    }
}
