package com.torirs.v4;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Rect;
import android.net.ConnectivityManager;
import android.net.NetworkInfo;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewTreeObserver;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;

import com.torirs.client.PluginSurfaces;

import java.io.File;

/**
 * One full-screen surface. What the phone tells goes to the native side as it comes (entry.c): what a
 * finger means is decided there. Its files directory holds what it plays.
 */
public final class MainActivity extends Activity implements SurfaceHolder.Callback
{
    static
    {
        System.loadLibrary("torirs4");
    }

    /** The file with the client's arguments in the files directory, and the extra that names the other one. */
    public static final String ARGUMENTS = "args.txt";
    /** The one that StartActivity writes after a sign-in. */
    public static final String START_ARGUMENTS = "start.txt";

    /* PlatformAndroid_TouchAction. */
    private static final int DOWN = 0;
    private static final int MOVE = 1;
    private static final int UP = 2;
    private static final int CANCEL = 3;
    /* The band at an edge in which the system's own swipe begins, and how long a finger there is held back. */
    private static final int EDGE_DP = 24;
    private static final int EDGE_MS = 150;
    /* Less than this is no keyboard, but a bar of the system. */
    private static final int KEYBOARD_ROWS_LEAST = 80;

    private boolean started;
    private Glass glass;
    /** The plugins' window over the game. The game's thread asks for it: chromeSurfaces(). */
    private PluginSurfaces pluginSurfaces;
    private BroadcastReceiver battery;

    private native void nativeStart(String directory, String argumentsFile);
    private native void nativeStop();
    private native void nativeSurface(Surface surface, int width, int height);
    private native void nativeDensity(int density);
    private native void nativeForeground(boolean is);
    private native void nativeTouch(int action, int finger, int x, int y);
    private native void nativeKey(int code, boolean down, int character);
    private native void nativeCovered(int rows);
    private native void nativeStatus(int batteryPercent, boolean charging, int network);

    /** Android types only into what says that it is a text editor. This one gets plain keys. */
    private static final class Glass extends SurfaceView
    {
        Glass(Context context)
        {
            super(context);
            setFocusable(true);
            setFocusableInTouchMode(true);
        }

        @Override
        public boolean onCheckIsTextEditor()
        {
            return true;
        }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo info)
        {
            info.inputType = InputType.TYPE_NULL;
            info.imeOptions = EditorInfo.IME_ACTION_NONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                    | EditorInfo.IME_FLAG_NO_FULLSCREEN;
            return new BaseInputConnection(this, false);
        }
    }

    @Override
    protected void onCreate(Bundle state)
    {
        super.onCreate(state);
        glass = new Glass(this);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        hideBars();
        glass.getHolder().addCallback(this);
        FrameLayout root = new FrameLayout(this);
        root.addView(glass);
        setContentView(root);
        pluginSurfaces = new PluginSurfaces(this, root, glass);
        glass.requestFocus();
        watchKeyboard();
        watchBattery();
        nativeDensity(Math.round(getResources().getDisplayMetrics().density));
    }

    private void hideBars()
    {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    /** A dialog, and the keyboard, bring them back. */
    @Override
    public void onWindowFocusChanged(boolean has)
    {
        super.onWindowFocusChanged(has);
        if (has)
            hideBars();
    }

    /** The run has ended. From its thread. */
    void over()
    {
        runOnUiThread(this::finish);
    }

    @Override
    protected void onResume()
    {
        super.onResume();
        nativeForeground(true);
    }

    @Override
    protected void onPause()
    {
        nativeForeground(false);
        super.onPause();
    }

    @Override
    protected void onDestroy()
    {
        unregisterReceiver(battery);
        nativeStop();
        super.onDestroy();
        /* The native side is made for one run of a process. */
        System.exit(0);
    }

    /* ---- the surface ---- */

    @Override
    public void surfaceCreated(SurfaceHolder holder)
    {
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height)
    {
        File directory = getExternalFilesDir(null);
        String arguments = getIntent().getStringExtra(ARGUMENTS);
        nativeSurface(holder.getSurface(), width, height);
        if (!started && directory != null)
            nativeStart(directory.getAbsolutePath(), START_ARGUMENTS.equals(arguments) ? START_ARGUMENTS : ARGUMENTS);
        started = true;
    }

    /** The app is left: the game goes on without a picture until there is another one. */
    @Override
    public void surfaceDestroyed(SurfaceHolder holder)
    {
        nativeSurface(null, 0, 0);
    }

    /* ---- the keyboard on the glass ---- */

    private void watchKeyboard()
    {
        if (Build.VERSION.SDK_INT >= 30)
        {
            glass.setOnApplyWindowInsetsListener((view, insets) ->
            {
                setCoveredRows(insets.getInsets(WindowInsets.Type.ime()).bottom);
                return insets;
            });
            return;
        }
        /* Before that nobody says it, but the window sees less. */
        glass.getViewTreeObserver().addOnGlobalLayoutListener(new ViewTreeObserver.OnGlobalLayoutListener()
        {
            private final Rect seen = new Rect();

            @Override
            public void onGlobalLayout()
            {
                glass.getWindowVisibleDisplayFrame(seen);
                int rows = glass.getRootView().getHeight() - seen.bottom;
                setCoveredRows(rows < KEYBOARD_ROWS_LEAST ? 0 : rows);
                if (rows < KEYBOARD_ROWS_LEAST)
                    hideBars();
            }
        });
    }

    /** The game lifts what is typed into, and a page of the plugins ends above the keyboard. */
    private void setCoveredRows(int rows)
    {
        nativeCovered(rows);
        pluginSurfaces.setKeyboard(rows);
    }

    /** v3's platform_android_chrome.c asks for it by this name, from the game's thread. */
    public Object chromeSurfaces()
    {
        return pluginSurfaces.surfaces;
    }

    /** From the game's thread. */
    void showKeyboard(final boolean shown)
    {
        runOnUiThread(() ->
        {
            InputMethodManager keyboard = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (shown)
            {
                glass.requestFocus();
                keyboard.showSoftInput(glass, 0);
            }
            else
                keyboard.hideSoftInputFromWindow(glass.getWindowToken(), 0);
        });
    }

    /** A keyboard on the glass sends Shift and forgets to let go of it: then each tap is a shift-click. */
    private static boolean isMadeUp(KeyEvent event)
    {
        return event.getDeviceId() == KeyCharacterMap.VIRTUAL_KEYBOARD && KeyEvent.isModifierKey(event.getKeyCode());
    }

    private static boolean isVolume(int code)
    {
        return code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN;
    }

    /** The back button is one of them: the game takes it as Escape. */
    @Override
    public boolean onKeyDown(int code, KeyEvent event)
    {
        if (isVolume(code))
            return super.onKeyDown(code, event);
        if (!isMadeUp(event))
            nativeKey(code, true, event.getUnicodeChar(event.getMetaState()));
        return true;
    }

    @Override
    public boolean onKeyUp(int code, KeyEvent event)
    {
        if (isVolume(code))
            return super.onKeyUp(code, event);
        if (!isMadeUp(event))
            nativeKey(code, false, 0);
        return true;
    }

    /* ---- fingers ---- */

    /* A finger that lands at an edge may be the system's swipe for its bars, which the game must not take for a
     * drag: it is held back until it has stood still for a moment, or was lifted. */
    private boolean held;
    private boolean ignored;
    private MotionEvent landed;
    private final Runnable letGo = this::letGo;

    private void letGo()
    {
        if (!held)
            return;
        held = false;
        send(DOWN, landed, 0);
    }

    private void send(int action, MotionEvent event, int at)
    {
        nativeTouch(action, event.getPointerId(at), (int) event.getX(at), (int) event.getY(at));
    }

    private boolean isAtEdge(MotionEvent event)
    {
        float band = EDGE_DP * getResources().getDisplayMetrics().density;
        return event.getX() < band || event.getY() < band || event.getX() >= glass.getWidth() - band
                || event.getY() >= glass.getHeight() - band;
    }

    /** True: it is not the game's, or not yet. */
    private boolean holdsBack(MotionEvent event)
    {
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN)
        {
            ignored = false;
            held = isAtEdge(event);
            landed = MotionEvent.obtain(event);
            if (held)
                glass.postDelayed(letGo, EDGE_MS);
            return held;
        }
        if (!held)
            return ignored;
        if (action == MotionEvent.ACTION_MOVE)
        {
            int slop = ViewConfiguration.get(this).getScaledTouchSlop();
            if (Math.hypot(event.getX() - landed.getX(), event.getY() - landed.getY()) <= slop)
                return true;
            held = false;
            ignored = true;
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL)
        {
            held = false;
            return true;
        }
        letGo();
        return false;
    }

    @Override
    public boolean onTouchEvent(MotionEvent event)
    {
        int at = event.getActionIndex();

        if (holdsBack(event))
            return true;
        switch (event.getActionMasked())
        {
        case MotionEvent.ACTION_DOWN:
        case MotionEvent.ACTION_POINTER_DOWN:
            send(DOWN, event, at);
            break;
        case MotionEvent.ACTION_MOVE:
            for (int i = 0; i < event.getPointerCount(); i++)
                send(MOVE, event, i);
            break;
        case MotionEvent.ACTION_UP:
        case MotionEvent.ACTION_POINTER_UP:
            send(UP, event, at);
            break;
        case MotionEvent.ACTION_CANCEL:
            for (int i = 0; i < event.getPointerCount(); i++)
                send(CANCEL, event, i);
            break;
        default:
            break;
        }
        return true;
    }

    /* ---- the battery and the network ---- */

    private void watchBattery()
    {
        battery = new BroadcastReceiver()
        {
            @Override
            public void onReceive(Context context, Intent intent)
            {
                int level = intent.getIntExtra(BatteryManager.EXTRA_LEVEL, 100);
                int scale = intent.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
                nativeStatus(level * 100 / scale, intent.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0, network());
            }
        };
        registerReceiver(battery, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
    }

    /** TORIRS_CMD_NETWORK_*. Asked when the battery says something, which it does every minute or so. */
    private int network()
    {
        NetworkInfo info = ((ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE)).getActiveNetworkInfo();
        if (info == null || !info.isConnected())
            return 0;
        return info.getType() == ConnectivityManager.TYPE_MOBILE ? 2 : 1;
    }

    /** From the game's thread. */
    void openPage(final String url)
    {
        runOnUiThread(() ->
        {
            Intent page = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            if (page.resolveActivity(getPackageManager()) != null)
                startActivity(page);
        });
    }
}
