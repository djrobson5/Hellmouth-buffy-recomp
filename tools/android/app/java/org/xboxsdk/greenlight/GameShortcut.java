package org.xboxsdk.greenlight;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.ComponentName;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;

import java.util.List;

/**
 * What the home-screen shortcut (GameBase.offerShortcut) starts. The system starts a pinned shortcut's intent with FLAG_ACTIVITY_NEW_TASK and
 * FLAG_ACTIVITY_CLEAR_TASK, which would destroy a game that is running (and a level load is such a start of the other twin, so the player would see
 * the game restart). So the shortcut starts this instead, in the app's default process and a task of its own (taskAffinity is empty): if the game's
 * task exists it is brought to the front, and if not the game is started as the launcher starts it. Either way this activity finishes at once.
 */
public class GameShortcut extends Activity {
    private static final String TAG = "Hellmouth";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            if (bringGameToFront()) {
                Log.i(TAG, "shortcut: brought the running game to the front");
            } else {
                Intent intent = new Intent(Intent.ACTION_MAIN);
                intent.addCategory(Intent.CATEGORY_LAUNCHER);
                intent.setComponent(new ComponentName(this, GameA.class));
                intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                startActivity(intent);
                Log.i(TAG, "shortcut: started the game");
            }
        } catch (Exception e) {
            Log.w(TAG, "shortcut: could not start or show the game: " + e);
        }
        finish();
    }

    private boolean isGame(ComponentName name) {
        if (name == null) return false;
        String cls = name.getClassName();
        return cls.equals(GameA.class.getName()) || cls.equals(GameB.class.getName());
    }

    /** True if one of this app's tasks is the game's (its first or its top activity is GameA or GameB), and it was moved to the front. */
    private boolean bringGameToFront() {
        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        List<ActivityManager.AppTask> tasks = am.getAppTasks();
        if (tasks == null) return false;
        for (ActivityManager.AppTask task : tasks) {
            try {
                ActivityManager.RecentTaskInfo info = task.getTaskInfo();
                if (info != null && (isGame(info.baseActivity) || isGame(info.topActivity))) {
                    task.moveToFront();
                    return true;
                }
            } catch (Exception e) {
                Log.w(TAG, "shortcut: a task could not be looked at: " + e);
            }
        }
        return false;
    }
}
