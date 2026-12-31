package com.torirs.client;

import android.app.Activity;
import android.graphics.Color;
import android.util.Log;
import android.util.TypedValue;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * "Find the fastest software renderer": times the game's software renderers on
 * this phone and keeps the best one, as picking it in Client Settings would.
 *
 * The timing and the saving are the native client's (src/main/main_renderer_check.h);
 * this is the button, the words and the way back to the phone's default. It is shown
 * beside Low memory mode on the screens before the game: the prod launcher and the
 * dev boot menu.
 *
 * It wants a loaded library that has not run the client yet. The prod launcher loads
 * its library near the end of its steps, so a press before that is remembered and
 * libraryReady() starts it.
 */
final class RendererCheck
{
    private static final String TAG = "torirs";

    /** The screen's side of it. */
    interface Host
    {
        /** Load the library if this screen can; false when it is not there yet. */
        boolean loadLibrary();

        /** The check has begun or ended: the game must not start between. */
        void onChecking(boolean checking);
    }

    private final Activity activity;
    private final Host host;
    private Button check;
    private Button forget;
    private TextView note;
    private boolean wanted;
    /** One in the process, whichever screen began it. The UI thread's. */
    private static boolean running;

    RendererCheck(Activity activity, Host host)
    {
        this.activity = activity;
        this.host = host;
    }

    /** `[saved, best kind, kind, frame us, ...]`; null when the client has run in
     *  this process. Blocks for a few seconds. */
    private static native int[] nativeCheck(String dataRoot);

    private static native boolean nativeForget();

    static boolean isRunning()
    {
        return running;
    }

    /** The library is loaded: a press that came before it starts now. */
    void libraryReady()
    {
        if( wanted )
            start();
    }

    View view()
    {
        float density = activity.getResources().getDisplayMetrics().density;
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, (int)(16 * density + 0.5f), 0, 0);

        LinearLayout buttons = new LinearLayout(activity);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        check = new Button(activity);
        check.setText("Find the fastest software renderer");
        check.setOnClickListener(new View.OnClickListener()
        {
            @Override
            public void onClick(View v)
            {
                start();
            }
        });
        buttons.addView(check);
        forget = new Button(activity);
        forget.setText("Use the default instead");
        forget.setVisibility(View.GONE);
        forget.setOnClickListener(new View.OnClickListener()
        {
            @Override
            public void onClick(View v)
            {
                forget();
            }
        });
        buttons.addView(forget);
        box.addView(buttons);

        note = new TextView(activity);
        note.setTextColor(Color.rgb(130, 130, 130));
        note.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        note.setText("Times the ways of drawing the game without the graphics chip, and keeps "
                + "the fastest for the next start. Takes a few seconds.");
        box.addView(note);
        return box;
    }

    private void start()
    {
        if( running )
            return;
        if( !host.loadLibrary() )
        {
            wanted = true;
            note.setText("Starts as soon as the game is ready…");
            return;
        }
        wanted = false;
        running = true;
        check.setEnabled(false);
        forget.setVisibility(View.GONE);
        note.setText("Testing…");
        host.onChecking(true);
        final String root = BootProfile.dataRoot(activity).getAbsolutePath();
        new Thread(new Runnable()
        {
            @Override
            public void run()
            {
                final String words = measure(root);
                activity.runOnUiThread(new Runnable()
                {
                    @Override
                    public void run()
                    {
                        running = false;
                        check.setEnabled(true);
                        note.setText(words);
                        forget.setVisibility(saved ? View.VISIBLE : View.GONE);
                        host.onChecking(false);
                    }
                });
            }
        }, "renderer-check").start();
    }

    /** Written by the check's thread before it posts, read by the UI's after. */
    private boolean saved;

    private String measure(String root)
    {
        saved = false;
        int[] r;
        try
        {
            r = nativeCheck(root);
        }
        catch( UnsatisfiedLinkError e )
        {
            /* The app is newer than the game pack the server has. */
            Log.w(TAG, "renderer check", e);
            return "This version of the game does not have the test yet.";
        }
        if( r == null )
            return "The game has already run. Close the app, open it again, and test before playing.";
        StringBuilder words = new StringBuilder();
        for( int i = 2; i + 1 < r.length; i += 2 )
            words.append(String.format("%s: %.0f fps\n", name(r[i]), 1e6 / Math.max(1, r[i + 1])));
        saved = r[0] != 0;
        words.append(saved ? "The game will start with " + name(r[1]) + "."
                : "The fastest is " + name(r[1]) + ", but it could not be saved.");
        return words.toString();
    }

    private void forget()
    {
        if( running )
            return;
        boolean ok = nativeForget();
        note.setText(ok ? "The game will start with the phone's default renderer."
                : "That could not be saved.");
        if( ok )
            forget.setVisibility(View.GONE);
    }

    /** enum ToriRS_RendererKind, in the words of the web page's device check. */
    private static String name(int kind)
    {
        switch( kind )
        {
        case 13:
            return "Software (z-buffer)";
        case 14:
            return "Software (RS z-buffer)";
        default:
            return "Software";
        }
    }
}
