package com.torirs.client;

import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.util.TypedValue;
import android.view.View;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Low memory mode: the player's toggle, off by default (owner, 2026-12-14:
 * "That low memory should be a toggle in the android app").
 *
 * On, the native client is started with TORIRS_LOW_MEMORY=1 -- the same
 * switch the web page sets (src/web/torirs_host.js lowMemoryDecide, read by
 * src/torirs_env.h torirs_env_low_memory): a software renderer draws, whatever
 * renderer was picked (src/render/renderer_launch.h), and no GPU context is
 * made. The pick stays stored and draws again when the mode is off.
 *
 * Shown on the screens before the game: the prod launcher (which waits for a
 * Play tap once it has been touched) and the dev boot menu. The native side
 * reads the variable once per process, so a change made after this process
 * already ran the client needs a new process: the prod launcher restarts for
 * it (staleInThisProcess); the dev app applies it at its next launch.
 * An env.txt line (platform_android_jni.c apply_env_file) is applied after
 * this and still wins, for a developer's A/B.
 */
final class LowMemorySetting
{
    private static final String TAG = "torirs";
    private static final String PREFS = "torirs_settings";
    private static final String KEY = "low_memory";

    private LowMemorySetting()
    {
    }

    static boolean isOn(Context context)
    {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY, false);
    }

    static void set(Context context, boolean on)
    {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY, on).apply();
    }

    /** What this process's native client was started with; null before the
     *  first start. The native side read it then and keeps it. */
    private static Boolean applied;

    /** The setting changed after this process's native client read it: only a
     *  new process applies it (LauncherActivity restarts for this). */
    static boolean staleInThisProcess(Context context)
    {
        return applied != null && applied.booleanValue() != isOn(context);
    }

    /** Before nativeStart (ClientActivity). The why is what the client's
     *  Status page shows on its "Memory class" row (client_settings.c). */
    static void applyToEnvironment(Context context)
    {
        boolean on = isOn(context);
        if( applied == null )
            applied = on;
        try
        {
            Os.setenv("TORIRS_LOW_MEMORY", on ? "1" : "0", true);
            Os.setenv("TORIRS_LOW_MEMORY_WHY", on ? "turned on in the app" : "the app's setting is off", true);
        }
        catch( ErrnoException e )
        {
            Log.w(TAG, "low memory mode: could not set the environment", e);
        }
        Log.i(TAG, "low memory mode: " + (on ? "on" : "off") + " (the app's setting)");
    }

    /** The toggle and its one-line explanation, for a settings-ish screen
     *  built in code (LauncherActivity, BootActivity). */
    static View view(final Activity activity)
    {
        float density = activity.getResources().getDisplayMetrics().density;
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, (int)(16 * density + 0.5f), 0, 0);

        CheckBox check = new CheckBox(activity);
        check.setText("Low memory mode");
        check.setTextColor(Color.WHITE);
        check.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        check.setChecked(isOn(activity));
        check.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener()
        {
            @Override
            public void onCheckedChanged(CompoundButton button, boolean on)
            {
                set(activity, on);
            }
        });
        box.addView(check);

        TextView note = new TextView(activity);
        note.setText("Uses less memory. The game is drawn in software and with less detail, whatever renderer you chose, "
                + "and may pause for a moment when the scene changes. Your renderer is back when "
                + "you turn this off. Takes effect the next time the game starts.");
        note.setTextColor(Color.rgb(130, 130, 130));
        note.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        box.addView(note);
        return box;
    }
}
