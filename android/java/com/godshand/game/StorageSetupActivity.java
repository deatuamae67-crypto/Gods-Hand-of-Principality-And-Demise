// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
package com.godshand.game;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;

/**
 * The game's first screen when it is started from its icon (issue #237: the
 * app never asked for the storage permission). The first time, it asks where
 * the game keeps its folders: the phone's own storage (.PulseforgeRewrite,
 * where any file manager reaches the mods and songs), for which Android asks
 * the player for access to the phone's files, or the app's own folder
 * (Android/data, no permission). Then the game starts there. The answer is
 * storage-type.txt, what Options > Storage type writes; that option changes
 * it later. Started any other way (the emulator test starts GameActivity
 * itself), nothing is asked.
 */
public class StorageSetupActivity extends Activity {
    private static final int ASK_FILES = 7;
    private boolean waitingForAccess = false;
    private boolean started = false;

    private File choiceFile() {
        File base = getExternalFilesDir(null);
        if (base != null) base.mkdirs();
        if (base == null || !base.isDirectory()) base = getFilesDir();
        return new File(base, "storage-type.txt");
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // A second copy of this screen on top of a running game (some
        // launchers start the icon's activity again): back to the game.
        if (!isTaskRoot() && getIntent() != null && Intent.ACTION_MAIN.equals(getIntent().getAction())) {
            finish();
            return;
        }
        if (savedInstanceState != null) waitingForAccess = savedInstanceState.getBoolean("waitingForAccess", false);
        if (choiceFile().exists()) {
            startGame();
            return;
        }
        if (!waitingForAccess) ask();
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("waitingForAccess", waitingForAccess);
    }

    /** The phone's language's text (res/values-*), English when it has none. */
    private String text(String name, String english) {
        try {
            int id = getResources().getIdentifier(name, "string", getPackageName());
            if (id != 0) return getString(id);
        } catch (Exception e) {
            // the English text
        }
        return english;
    }

    private boolean hasAccess() {
        try {
            if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
            if (Build.VERSION.SDK_INT < 23) return true;
            return checkSelfPermission("android.permission.WRITE_EXTERNAL_STORAGE") == PackageManager.PERMISSION_GRANTED;
        } catch (Exception e) {
            return false;
        }
    }

    private void ask() {
        AlertDialog dialog = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(text("storage_title", "Where should the game keep its folders?"))
                .setMessage(text("storage_message", "Phone's storage: the .PulseforgeRewrite folder, where any file manager reaches the mods, songs and saves. Android asks for access to the phone's files.\n\nApp's folder: Android/data, the app's own (no permission; some file managers cannot open it).\n\nOptions > Storage type changes it later."))
                .setPositiveButton(text("storage_phone", "Phone's storage"), new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        if (hasAccess()) {
                            choose(true);
                            return;
                        }
                        waitingForAccess = true;
                        if (!askAccess()) {
                            waitingForAccess = false;
                            choose(false);
                        }
                    }
                })
                .setNegativeButton(text("storage_app", "App's folder"), new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        choose(false);
                    }
                })
                .setCancelable(false)
                .create();
        dialog.show();
    }

    /** Android's question (6 to 10) or its All files access page (11 and later); false when neither opened. */
    private boolean askAccess() {
        try {
            if (Build.VERSION.SDK_INT >= 30) {
                try {
                    startActivity(new Intent("android.settings.MANAGE_APP_ALL_FILES_ACCESS_PERMISSION",
                            Uri.parse("package:" + getPackageName())));
                } catch (Exception e) {
                    startActivity(new Intent("android.settings.MANAGE_ALL_FILES_ACCESS_PERMISSION"));
                }
                return true;
            }
            requestPermissions(new String[] {"android.permission.READ_EXTERNAL_STORAGE",
                    "android.permission.WRITE_EXTERNAL_STORAGE"}, ASK_FILES);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode != ASK_FILES || !waitingForAccess) return;
        waitingForAccess = false;
        choose(hasAccess());
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Back from the All files access page (Android 11 and later).
        if (waitingForAccess && Build.VERSION.SDK_INT >= 30) {
            waitingForAccess = false;
            choose(hasAccess());
        }
    }

    /** The phone's storage only with the access to it; without, the app's own folder, as before. */
    private void choose(boolean phone) {
        if (phone && !hasAccess()) phone = false;
        try {
            FileOutputStream out = new FileOutputStream(choiceFile());
            out.write((phone ? "external\n" : "data\n").getBytes("UTF-8"));
            out.close();
        } catch (Exception e) {
            // not kept: asked again at the next start
        }
        if (!phone) {
            try {
                Toast.makeText(this, text("storage_app_chosen", "The game keeps its folders in the app's own folder (Options > Storage type changes it)."), Toast.LENGTH_LONG).show();
            } catch (Exception e) {
                // no message: the game starts all the same
            }
        }
        startGame();
    }

    private void startGame() {
        if (started) return;
        started = true;
        Intent i = new Intent(this, GameActivity.class);
        Intent from = getIntent();
        if (from != null && from.getExtras() != null) i.putExtras(from.getExtras());
        try {
            startActivity(i);
            overridePendingTransition(0, 0);
        } catch (Exception e) {
            // nothing to start: the screen closes
        }
        finish();
    }
}
