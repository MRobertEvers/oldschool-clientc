package com.torirs.client;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.Uri;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkInfo;
import android.os.BatteryManager;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.util.DisplayMetrics;
import android.view.Gravity;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewTreeObserver;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.FrameLayout;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * The client itself: a Surface, a stream of input, and the native frame loop.
 *
 * <h2>What this class does and does not do</h2>
 *
 * It does four things: hand the native side a Surface, forward touches and
 * keys, tell it the display density, and stop it cleanly. It does NOT decide
 * anything about a frame, translate a gesture, or map a key -- all of that is
 * in C, where every other platform's version of it already lives
 * (src/platform/platform_android.c, src/input/torirs_touch.c). A gesture policy
 * written here would be a second one, and it would drift from the one the
 * desktop and web builds share.
 *
 * <h2>Why the surface is not a GLSurfaceView</h2>
 *
 * The client owns its own render loop and its own EGL context; a GLSurfaceView
 * would bring a second render thread and a second context with its own opinion
 * about when a frame starts. A plain SurfaceView hands over an ANativeWindow
 * and stays out of the way, which is what both the software presenter and the
 * GLES2 renderer want.
 */
public final class ClientActivity extends Activity implements SurfaceHolder.Callback
{
    /** Absolute path of the boot manifest to run. @see BootActivity. */
    public static final String EXTRA_MANIFEST = "com.torirs.client.MANIFEST";

    /*
     * Must match enum PlatformAndroid_TouchAction in
     * src/platform/platform_android.h. Three integers rather than a shared
     * header because there is no way to share one, and because the C side
     * restates Android's KeyEvent constants for the same reason.
     */
    private static final int TOUCH_DOWN = 0;
    private static final int TOUCH_MOVE = 1;
    private static final int TOUCH_UP = 2;
    /** The system took the finger: it ends and is never a click
     *  (PLATFORM_ANDROID_TOUCH_CANCEL). */
    private static final int TOUCH_CANCEL = 3;

    /*
     * Must match enum ToriRS_CmdNetworkKind in src/cmd/cmdbus.h, for the same
     * reason the touch actions above restate theirs.
     */
    private static final int NETWORK_NONE = 0;
    private static final int NETWORK_WIFI = 1;
    private static final int NETWORK_CELLULAR = 2;

    /*
     * No static System.loadLibrary: WHICH library this process runs is the
     * flavor's to say (NativeLibrary.java, one per flavor). The dev app loads
     * the one packaged in the APK; the prod app loads the game pack its
     * launcher downloaded, and a ClientActivity restored straight into a fresh
     * process has none yet and goes back through the launcher.
     */
    private boolean nativeReady;

    private SurfaceView surfaceView;
    private FrameLayout rootLayout;
    /** Added to the next run's command line, once: the session a renderer
     *  restart reconnects to (`--user`, `--resume`). @see #restartClient. */
    private String[] restartArgs = new String[0];
    private Button hideKeyboardButton;
    /** Surface rows the soft keyboard covers, as last reported to the client. */
    private int imeInset;
    /** The chrome's own surfaces, for a client that asks for them. */
    private volatile ChromeSurfaces chromeSurfaces;
    /** The system UI visibility the system last reported; -1 before the first. */
    private int systemUiVisibility = -1;
    private final Rect barFrame = new Rect();
    /** How long a navigation bar the system brought back stays before it is
     *  hidden again: long enough for a person who swiped it in to use it. */
    private static final long SYSTEM_BARS_REHIDE_MS = 2000;
    /** How long a bar cover that GROWS waits before it is applied (API 30+):
     *  long enough for the system's own re-hide after a keyboard or at boot. */
    private static final long SYSTEM_BARS_SETTLE_MS = 250;
    /** The cover waiting out SYSTEM_BARS_SETTLE_MS: left, top, right, bottom. */
    private final int[] pendingBarCover = new int[4];
    /** The plugin edge tab; shown when the client asks. @see #showPluginTab. */
    private PluginTabView pluginTab;
    private boolean started;

    /** Latest battery reading, held so a network change can report both
     *  numbers together. @see #reportDeviceStatus. */
    private int batteryPercent = 100;
    private int batteryCharging = 1;
    private BroadcastReceiver batteryReceiver;
    private BroadcastReceiver connectivityReceiver;
    private ConnectivityManager.NetworkCallback networkCallback;

    /**
     * A SurfaceView the IME will agree to type into.
     *
     * A plain SurfaceView is not a text editor: onCreateInputConnection
     * returns null, so no input session ever binds, and InputMethodManager
     * quietly drops showSoftInput for a view it is not serving -- the request
     * reached Java (the Hide-keyboard button appeared) and the keyboard never
     * did. This is the same problem every game engine hits on Android, and
     * the fix is the one they all ship: declare a dummy editor.
     *
     * TYPE_NULL is the whole contract: it tells the IME "no text field --
     * send raw key events", which the dummy BaseInputConnection also enforces
     * by synthesising KeyEvents for anything the IME commits as text. Those
     * events run the normal dispatch, the SurfaceView handles none of them,
     * and they land in the activity's onKeyDown/onKeyUp exactly where the
     * hardware keys already do -- so the C side sees one key stream and never
     * learns which kind of keyboard produced it.
     *
     * NO_EXTRACT_UI / NO_FULLSCREEN keep the landscape IME from replacing the
     * whole screen with its own editor box, which is what a landscape phone
     * otherwise does to an app it cannot show inline text for.
     */
    private static final class ClientSurfaceView extends SurfaceView
    {
        ClientSurfaceView(Context context)
        {
            super(context);
        }

        @Override
        public boolean onCheckIsTextEditor()
        {
            return true;
        }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo outAttrs)
        {
            outAttrs.inputType = InputType.TYPE_NULL;
            outAttrs.imeOptions = EditorInfo.IME_ACTION_NONE
                    | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                    | EditorInfo.IME_FLAG_NO_FULLSCREEN;
            return new BaseInputConnection(this, false);
        }
    }

    /* ---- native ---------------------------------------------------------- */

    private native void nativeStart(String[] args, String dataRoot);
    private native void nativeSurfaceChanged(Surface surface, int width, int height);
    private native void nativeSetDensity(int density);
    private native void nativeSetForeground(int foreground);
    private native void nativeTouch(int action, int pointerId, int x, int y);
    private native void nativeKey(int keycode, int down, int unicode);
    private native void nativeKeyboardInset(int bottomPx);
    private native void nativeDeviceStatus(int batteryPercent, int batteryCharging, int networkKind);
    private native void nativeStop();
    private native void nativePluginChromeToggle();
    /** TORIRS_ANDROID_JNI_ABI of the loaded library (platform_android.h). */
    static native int nativeJniAbi();

    /* ---- lifecycle ------------------------------------------------------- */

    @Override
    protected void onCreate(Bundle savedInstanceState)
    {
        super.onCreate(savedInstanceState);

        if( !NativeLibrary.prepare(this) )
        {
            finish();
            return;
        }
        nativeReady = true;

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        surfaceView = newSurfaceView();

        /*
         * The surface, with a "Hide keyboard" button floating over it.
         *
         * The button exists because Android's soft keyboard has no dismiss
         * affordance of its own that this app can rely on: Back closes it on
         * most devices, but Back is ALSO the client's Escape (see
         * android_keycode_to_torirsk), so a user pressing it to put the
         * keyboard away also closes whatever interface they were typing into.
         * An explicit button separates the two.
         *
         * It is visible only while the keyboard is up -- a permanent button
         * over the viewport would cover part of the world for a control that is
         * almost never wanted.
         */
        hideKeyboardButton = new Button(this);
        hideKeyboardButton.setText("Hide keyboard");
        hideKeyboardButton.setVisibility(View.GONE);
        hideKeyboardButton.setOnClickListener(new View.OnClickListener()
        {
            @Override
            public void onClick(View v)
            {
                showSoftKeyboard(false);
            }
        });
        rootLayout = new FrameLayout(this);
        rootLayout.addView(
                surfaceView,
                new FrameLayout.LayoutParams(
                        FrameLayout.LayoutParams.MATCH_PARENT,
                        FrameLayout.LayoutParams.MATCH_PARENT));
        FrameLayout.LayoutParams keyboardButtonLayout = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT);
        keyboardButtonLayout.gravity = Gravity.TOP | Gravity.END;
        rootLayout.addView(hideKeyboardButton, keyboardButtonLayout);

        /*
         * The plugin edge tab, hidden until the client asks for its plugin
         * chrome (PlatformWindow_PluginChromeShow): a tab over a client with
         * the plugins switched off would be a dead button.
         *
         * Small, and in the top-right corner, flush with the screen's edge
         * even where that is the notch or the rounded corner: the game's own
         * 2D interface keeps clear of the unsafe area, so the tab sitting in
         * it covers nothing the player needs.
         */
        final float density = getResources().getDisplayMetrics().density;
        pluginTab = new PluginTabView(this, (int)(16 * density + 0.5f), (int)(30 * density + 0.5f));
        pluginTab.setVisibility(View.GONE);
        pluginTab.setOnClickListener(new View.OnClickListener()
        {
            @Override
            public void onClick(View v)
            {
                nativePluginChromeToggle();
            }
        });
        FrameLayout.LayoutParams pluginTabLayout = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT);
        pluginTabLayout.gravity = Gravity.TOP | Gravity.END;
        rootLayout.addView(pluginTab, pluginTabLayout);
        chromeSurfaces = new ChromeSurfaces(this, rootLayout, surfaceView);
        /* The cutout's safe insets (API 28+; before that a screen has none to
         * report), so the tab's chevron sits clear of the notch. */
        /*
         * The two share the top-right corner, so the keyboard button stands
         * BESIDE the tab, never over it: its right margin is the tab's width
         * (its cutout reach included) while the tab is shown. Stacked in one
         * gravity, the 48dp button covered the 16dp tab whenever the keyboard
         * was up -- the login form on the Moto X (2026-12-03) -- and the tab
         * could not be tapped. Both sit inside the root's system-bar padding,
         * so a bar on either side moves them together in either rotation.
         */
        pluginTab.addOnLayoutChangeListener(new View.OnLayoutChangeListener()
        {
            @Override
            public void onLayoutChange(View v, int left, int top, int right, int bottom,
                    int oldLeft, int oldTop, int oldRight, int oldBottom)
            {
                if( right - left != oldRight - oldLeft )
                    placeHideKeyboardButton();
            }
        });
        if( Build.VERSION.SDK_INT >= 28 )
        {
            pluginTab.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener()
            {
                @Override
                public WindowInsets onApplyWindowInsets(View v, WindowInsets insets)
                {
                    android.view.DisplayCutout cutout = insets.getDisplayCutout();
                    if( cutout != null )
                        pluginTab.setSafeInsets(cutout.getSafeInsetTop(), cutout.getSafeInsetRight());
                    else
                        pluginTab.setSafeInsets(0, 0);
                    return insets;
                }
            });
        }
        setContentView(rootLayout);
        surfaceView.requestFocus();

        /*
         * Tell the native side how much of the surface the soft keyboard is
         * covering, so the client can slide its chat line and login inputs up
         * from under it. Two listeners, because the signal has two eras:
         *
         *   API 30+ -- the window dispatches ime() insets to a fullscreen
         *   window as well, so the listener is the whole answer.
         *
         *   Older -- there is no ime inset type. The visible-display-frame
         *   comparison is the classic substitute; under this activity's
         *   fullscreen theme some devices never shrink the frame, and on those
         *   the report simply stays 0 -- the client keeps working with the
         *   keyboard over its chat, which is exactly what it did before this
         *   listener existed.
         *
         * Both report through one method so the native side has one number and
         * no opinion about which era produced it.
         */
        final View insetRoot = rootLayout;
        if( Build.VERSION.SDK_INT >= 30 )
        {
            insetRoot.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener()
            {
                @Override
                public WindowInsets onApplyWindowInsets(View v, WindowInsets insets)
                {
                    int ime = insets.getInsets(WindowInsets.Type.ime()).bottom;
                    reportImeInset(ime);
                    /* The bars actually shown (getInsets is 0 for a hidden
                     * one; the ignoring-visibility form is the stable one). */
                    android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars());
                    settleSystemBarCover(bars.left, bars.top, bars.right, ime > 0 ? 0 : bars.bottom);
                    return insets;
                }
            });
        }
        else
        {
            insetRoot.getViewTreeObserver().addOnGlobalLayoutListener(
                    new ViewTreeObserver.OnGlobalLayoutListener()
            {
                private final Rect visible = new Rect();

                @Override
                public void onGlobalLayout()
                {
                    insetRoot.getWindowVisibleDisplayFrame(visible);
                    View root = insetRoot.getRootView();
                    int covered = root.getHeight() - visible.bottom;
                    /* A sliver can be reported with no keyboard up (system
                     * bars settling); a keyboard is never that short. */
                    if( covered < 80 )
                        covered = 0;
                    reportImeInset(covered);
                    measureSystemBarCover();
                }
            });
        }
        /* The bars come back (the keyboard brings the navigation bar and
         * clears the hide flags on 5.x; so can a dialog or the system): hide
         * them again once they are not wanted. */
        getWindow().getDecorView().setOnSystemUiVisibilityChangeListener(
                new View.OnSystemUiVisibilityChangeListener()
        {
            @Override
            public void onSystemUiVisibilityChange(int visibility)
            {
                android.util.Log.i("torirs", "system ui visibility 0x" + Integer.toHexString(visibility)
                        + (imeInset > 0 ? " (keyboard up)" : ""));
                systemUiVisibility = visibility;
                /* No layout pass follows a bar that comes or goes under the
                 * LAYOUT_HIDE_NAVIGATION flags, so the cover is measured here
                 * too -- and once more a moment later, when the window's
                 * visible frame has caught up with the bar. */
                measureSystemBarCover();
                rootLayout.removeCallbacks(measureSystemBarCoverLater);
                rootLayout.postDelayed(measureSystemBarCoverLater, 300);
                if( (visibility & View.SYSTEM_UI_FLAG_HIDE_NAVIGATION) == 0 )
                    scheduleHideSystemBars();
            }
        });

        nativeSetDensity(displayDensityBucket());
        startDeviceStatusReports();
    }

    @Override
    protected void onResume()
    {
        super.onResume();
        if( nativeReady )
            nativeSetForeground(1);
        hideSystemBars();
    }

    /**
     * Immersive: no status bar, no navigation bar, until the person swipes one
     * in from the edge (and then only for a moment).
     *
     * The bars are not decoration on a phone this lane targets: the navigation
     * bar took 84 of a 1280x720 screen's columns, and the canvas is sized from
     * the surface (app_mobile_fit_floor), so every column it took was a smaller
     * game. Re-applied on focus, because a dialog, the keyboard or a swipe
     * brings the bars back and clears the flags.
     */
    private void hideSystemBars()
    {
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus)
    {
        super.onWindowFocusChanged(hasFocus);
        if( hasFocus )
            hideSystemBars();
    }

    /** The game's surface view, callbacks attached. */
    private SurfaceView newSurfaceView()
    {
        SurfaceView view = new ClientSurfaceView(this);
        view.getHolder().addCallback(this);
        /* The view has to be focusable in touch mode or it never receives key
         * events from a hardware or soft keyboard. */
        view.setFocusable(true);
        view.setFocusableInTouchMode(true);
        return view;
    }

    /**
     * Stop the client and start it again on a NEW SurfaceView. Called from the
     * frame thread when the player picks a renderer that presents the other
     * way (PlatformWindow_RequestRestart): a Surface the CPU has drawn into can
     * never become EGL's, nor the reverse, but a new one can be either. The
     * pick is saved by the client's own shutdown, and the next run reads it
     * before it makes its window (MainRenderer_SavedPick).
     *
     * A reconnect, not a logout: `args` is the session the next run asks for
     * back (`--user <name> --resume <token>`, the GAMERECONNECT a reloaded
     * browser tab makes), empty when the player was not in the game. No
     * password is in it -- a refused reconnect shows the title, as on the web.
     *
     * Posted: the caller is the frame thread, and nativeStop joins it -- it
     * must be free to finish its frame and see the quit.
     */
    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void restartClient(final String[] args)
    {
        runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                if( !started || rootLayout == null )
                    return;
                restartArgs = args != null ? args : new String[0];
                nativeStop();
                started = false;
                int index = rootLayout.indexOfChild(surfaceView);
                /* Its surfaceDestroyed hands the native side a null window,
                 * which a stopped client ignores. */
                rootLayout.removeView(surfaceView);
                surfaceView = newSurfaceView();
                rootLayout.addView(
                        surfaceView,
                        index,
                        new FrameLayout.LayoutParams(
                                FrameLayout.LayoutParams.MATCH_PARENT,
                                FrameLayout.LayoutParams.MATCH_PARENT));
                chromeSurfaces = new ChromeSurfaces(ClientActivity.this, rootLayout, surfaceView);
                surfaceView.requestFocus();
                /* surfaceChanged on the new view starts the next run. */
            }
        });
    }

    @Override
    protected void onPause()
    {
        if( nativeReady )
            nativeSetForeground(0);
        super.onPause();
    }

    private void reportImeInset(int bottom)
    {
        int was = imeInset;
        imeInset = Math.max(0, bottom);
        nativeKeyboardInset(imeInset);
        if( chromeSurfaces != null )
            chromeSurfaces.setKeyboard(imeInset);
        /* The keyboard went away: the bars it brought go with it. */
        if( was > 0 && imeInset == 0 )
            scheduleHideSystemBars();
    }

    /*
     * The system bars' cover, as the root's padding: while a bar is shown
     * (the keyboard brought it, the device refuses immersive, the moment
     * before the re-hide), the game's surface is laid out in what is visible
     * -- 1196x720 on a 1280x720 phone with its navigation bar up -- and the
     * client, which sizes its canvas from the surface, lays its whole frame
     * out at that size, a screen size it supports like any other. Drawn under
     * the bar instead, the minimap and the right-hand stones were cut off at
     * x=1196 (2026-12-03, Moto X, Android 5.1). The keyboard is not in this:
     * its cover is the keyboard inset's (the chat slides up, the world stays).
     */
    private void measureSystemBarCover()
    {
        /* API 30+: the insets listener says it, from the bars actually shown. */
        if( Build.VERSION.SDK_INT >= 30 || rootLayout == null )
            return;
        /* Hidden is hidden: the visible frame can still hold the bar a moment
         * after it went. */
        if( systemUiVisibility >= 0 && (systemUiVisibility & View.SYSTEM_UI_FLAG_HIDE_NAVIGATION) != 0 )
        {
            applySystemBarCover(0, 0, 0, 0);
            return;
        }
        View root = rootLayout.getRootView();
        rootLayout.getWindowVisibleDisplayFrame(barFrame);
        int covered = root.getHeight() - barFrame.bottom;
        /* A navigation bar along the bottom is shorter than any keyboard; a
         * keyboard's cover is the keyboard inset's, not this. */
        applySystemBarCover(barFrame.left, barFrame.top, root.getWidth() - barFrame.right, covered < 80 ? covered : 0);
    }

    private final Runnable measureSystemBarCoverLater = new Runnable()
    {
        @Override
        public void run()
        {
            measureSystemBarCover();
        }
    };

    /*
     * API 30+: the insets listener's cover, held back while it grows.
     *
     * The system reports bars for a single insets pass that it takes away
     * again a few milliseconds later: at boot, before the immersive flags
     * land (status 66 + navigation 132 on a Pixel 3a, then 0); and as the
     * keyboard goes under gesture navigation, when the gesture bar it hid is
     * reported for a moment before the system re-hides it (bottom 44, then 0,
     * 17 ms apart; Android 12 emulator, 2026-12-03). Applied at once, each was
     * a relayout of the whole client to a smaller surface and straight back.
     * So a cover that grows waits SYSTEM_BARS_SETTLE_MS and is applied only
     * if the bars are still there; one that shrinks or stays applies now.
     */
    private void settleSystemBarCover(int left, int top, int right, int bottom)
    {
        rootLayout.removeCallbacks(applyPendingBarCover);
        if( left <= rootLayout.getPaddingLeft() && top <= rootLayout.getPaddingTop()
                && right <= rootLayout.getPaddingRight() && bottom <= rootLayout.getPaddingBottom() )
        {
            applySystemBarCover(left, top, right, bottom);
            return;
        }
        pendingBarCover[0] = left;
        pendingBarCover[1] = top;
        pendingBarCover[2] = right;
        pendingBarCover[3] = bottom;
        android.util.Log.i("torirs", "system bars cover wait " + left + "," + top + "," + right + "," + bottom);
        rootLayout.postDelayed(applyPendingBarCover, SYSTEM_BARS_SETTLE_MS);
    }

    private final Runnable applyPendingBarCover = new Runnable()
    {
        @Override
        public void run()
        {
            applySystemBarCover(pendingBarCover[0], pendingBarCover[1], pendingBarCover[2], pendingBarCover[3]);
        }
    };

    private void applySystemBarCover(int left, int top, int right, int bottom)
    {
        left = Math.max(0, left);
        top = Math.max(0, top);
        right = Math.max(0, right);
        bottom = Math.max(0, bottom);
        if( rootLayout.getPaddingLeft() == left && rootLayout.getPaddingTop() == top
                && rootLayout.getPaddingRight() == right && rootLayout.getPaddingBottom() == bottom )
            return;
        android.util.Log.i("torirs", "system bars cover " + left + "," + top + "," + right + "," + bottom);
        rootLayout.setPadding(left, top, right, bottom);
    }

    /* Hide the bars again a moment after they came back, unless the keyboard
     * is up (its own dismissal re-hides them): a re-hide under an open
     * keyboard on 5.x takes the navigation bar's Back away from it. */
    private void scheduleHideSystemBars()
    {
        if( rootLayout == null )
            return;
        rootLayout.removeCallbacks(hideSystemBarsLater);
        if( imeInset > 0 )
            return;
        rootLayout.postDelayed(hideSystemBarsLater, SYSTEM_BARS_REHIDE_MS);
    }

    private final Runnable hideSystemBarsLater = new Runnable()
    {
        @Override
        public void run()
        {
            if( imeInset == 0 )
                hideSystemBars();
        }
    };

    /* ---- battery and network --------------------------------------------- */

    /**
     * Watch the battery and the network link, and report both to the client.
     *
     * The CS2 scripts ask for all three numbers -- percentage, charging, wifi
     * -- and the answers are Android's to give. Level state, not events: each
     * source updates its half and then reports both, and the native side
     * coalesces to one command per change (src/platform/platform_android.c).
     *
     * ACTION_BATTERY_CHANGED is sticky, so registerReceiver hands back the
     * current reading and the first report happens here rather than whenever
     * the battery next moves a percent.
     */
    private void startDeviceStatusReports()
    {
        batteryReceiver = new BroadcastReceiver()
        {
            @Override
            public void onReceive(Context context, Intent intent)
            {
                applyBatteryIntent(intent);
            }
        };
        Intent sticky = registerReceiver(
                batteryReceiver, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        applyBatteryIntent(sticky);

        /*
         * The link, which has two eras like the keyboard inset does. API 24+
         * has a default-network callback; below that the broadcast is the only
         * signal, and it is not optional -- a battery tick can be minutes away
         * (measured on an API 22 phone: wifi off, and the client still said
         * wifi), so without this the answer is simply wrong for that long.
         */
        if( Build.VERSION.SDK_INT >= 24 )
        {
            ConnectivityManager cm =
                    (ConnectivityManager)getSystemService(Context.CONNECTIVITY_SERVICE);
            if( cm != null )
            {
                networkCallback = new ConnectivityManager.NetworkCallback()
                {
                    @Override
                    public void onAvailable(Network network)
                    {
                        reportDeviceStatus();
                    }

                    @Override
                    public void onLost(Network network)
                    {
                        reportDeviceStatus();
                    }

                    @Override
                    public void onCapabilitiesChanged(Network network, NetworkCapabilities caps)
                    {
                        reportDeviceStatus();
                    }
                };
                try
                {
                    cm.registerDefaultNetworkCallback(networkCallback);
                }
                catch( RuntimeException e )
                {
                    /* Some devices refuse the registration (too many callbacks
                     * process-wide). The battery tick still refreshes the link,
                     * so this is a slower answer, not a missing one. */
                    networkCallback = null;
                }
            }
        }
        else
        {
            connectivityReceiver = new BroadcastReceiver()
            {
                @Override
                public void onReceive(Context context, Intent intent)
                {
                    reportDeviceStatus();
                }
            };
            registerReceiver(
                    connectivityReceiver,
                    new IntentFilter(ConnectivityManager.CONNECTIVITY_ACTION));
        }
    }

    private void stopDeviceStatusReports()
    {
        if( batteryReceiver != null )
        {
            unregisterReceiver(batteryReceiver);
            batteryReceiver = null;
        }
        if( connectivityReceiver != null )
        {
            unregisterReceiver(connectivityReceiver);
            connectivityReceiver = null;
        }
        if( networkCallback != null )
        {
            ConnectivityManager cm =
                    (ConnectivityManager)getSystemService(Context.CONNECTIVITY_SERVICE);
            if( cm != null )
                cm.unregisterNetworkCallback(networkCallback);
            networkCallback = null;
        }
    }

    /** Take the battery half from a BATTERY_CHANGED intent, then report. */
    private void applyBatteryIntent(Intent intent)
    {
        if( intent == null )
            return;

        int level = intent.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
        int scale = intent.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
        int status = intent.getIntExtra(BatteryManager.EXTRA_STATUS, -1);

        if( level >= 0 && scale > 0 )
            batteryPercent = (level * 100) / scale;
        batteryCharging = (status == BatteryManager.BATTERY_STATUS_CHARGING
                || status == BatteryManager.BATTERY_STATUS_FULL) ? 1 : 0;
        reportDeviceStatus();
    }

    private void reportDeviceStatus()
    {
        nativeDeviceStatus(batteryPercent, batteryCharging, currentNetworkKind());
    }

    /**
     * Which link the device is on right now, as a NETWORK_* value.
     *
     * Anything that is not cellular and is connected counts as wifi: what the
     * scripts do with the answer is decide whether the connection is the
     * metered one, and ethernet or a dock is not.
     */
    private int currentNetworkKind()
    {
        ConnectivityManager cm =
                (ConnectivityManager)getSystemService(Context.CONNECTIVITY_SERVICE);
        if( cm == null )
            return NETWORK_NONE;

        if( Build.VERSION.SDK_INT >= 23 )
        {
            Network active = cm.getActiveNetwork();
            if( active == null )
                return NETWORK_NONE;
            NetworkCapabilities caps = cm.getNetworkCapabilities(active);
            if( caps == null )
                return NETWORK_NONE;
            if( caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) )
                return NETWORK_CELLULAR;
            return NETWORK_WIFI;
        }

        NetworkInfo info = cm.getActiveNetworkInfo();
        if( info == null || !info.isConnected() )
            return NETWORK_NONE;
        return info.getType() == ConnectivityManager.TYPE_MOBILE
                ? NETWORK_CELLULAR
                : NETWORK_WIFI;
    }

    @Override
    protected void onDestroy()
    {
        super.onDestroy();
        stopDeviceStatusReports();
        if( started )
        {
            /*
             * Blocks until the frame loop has finished its frame and shut the
             * client down. Android allows this in onDestroy, and the
             * alternative -- letting the process be killed with the preference
             * file or the incremental cache half-written -- is how a save gets
             * corrupted.
             */
            nativeStop();
            started = false;
        }
    }

    /* ---- the surface ----------------------------------------------------- */

    @Override
    public void surfaceCreated(SurfaceHolder holder)
    {
        /*
         * Deliberately empty. A surface without a size is not yet useful to the
         * renderer, and surfaceChanged is always called right after this with
         * one -- so publishing here would only mean publishing twice, the first
         * time with nothing the native side can size a canvas from.
         */
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height)
    {
        nativeSurfaceChanged(holder.getSurface(), width, height);

        if( !started )
        {
            /*
             * The client starts only once there is a surface to draw on. It
             * could be started earlier -- PlatformWindow_Init waits for the
             * window anyway -- but starting it here means the first thing the
             * frame loop ever sees is a real size, so nothing boots at a
             * placeholder resolution and relayouts a moment later.
             */
            /* Low memory mode, the player's setting (LowMemorySetting): the
             * environment the native client reads, set before it can. */
            LowMemorySetting.applyToEnvironment(this);
            nativeStart(buildArgs(), BootProfile.dataRoot(this).getAbsolutePath());
            started = true;
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder)
    {
        /*
         * Android takes the Surface back whenever the activity stops, and gives
         * a DIFFERENT one back on resume. The frame loop keeps running across
         * this: the world ticks and the network drains, and Present simply has
         * nowhere to put a picture until a surface returns.
         *
         * Publishing the null BEFORE returning is what makes that safe -- the C
         * side must not still be holding this surface when this method returns,
         * because Android destroys it the moment it does.
         */
        nativeSurfaceChanged(null, 0, 0);
    }

    /* ---- argv ------------------------------------------------------------ */

    /**
     * The command line, exactly as a desktop invocation would spell it.
     *
     * This is the whole reason the Android app needs no configuration format of
     * its own: the client is configured by argv and a manifest on every host,
     * and this method is the only place that changes between them.
     */
    private String[] buildArgs()
    {
        List<String> args = new ArrayList<>();

        String manifest = getIntent().getStringExtra(EXTRA_MANIFEST);
        if( manifest != null )
        {
            args.add("--manifest");
            args.add(manifest);
        }

        /*
         * Where the client may WRITE -- preferences, saves, the incremental
         * cache -- is not an argument. It is the process's working directory
         * and $HOME, which the native side sets from the dataRoot passed to
         * nativeStart; see place_process() in platform_android_jni.c. The
         * client reads both the same way it does on any other host.
         */

        /*
         * An extra_args file lets a profile be tried with a flag -- --gles2 to
         * take the GPU path, --offline, a --connect override -- without
         * rebuilding the APK. One argument per line, blank lines and '#'
         * comments ignored.
         */
        args.addAll(readExtraArgs());

        /* Last, so they win over the manifest and extra_args alike (main.c:
         * within a layer the last value of a flag stands). Once only: a later
         * start is a new session, not this one again. */
        for( String a : restartArgs )
            args.add(a);
        restartArgs = new String[0];

        return args.toArray(new String[0]);
    }

    private List<String> readExtraArgs()
    {
        List<String> extra = new ArrayList<>();
        File f = new File(BootProfile.dataRoot(this), "extra_args.txt");

        if( !f.isFile() )
            return extra;
        try( java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f)) )
        {
            String line;
            while( (line = r.readLine()) != null )
            {
                line = line.trim();
                if( line.isEmpty() || line.startsWith("#") )
                    continue;
                extra.add(line);
            }
        }
        catch( Exception ignored )
        {
            /* A missing or unreadable extras file is not a boot failure: it is
             * an optional override, and the profile is still perfectly
             * bootable without it. */
        }
        return extra;
    }

    /* ---- input ----------------------------------------------------------- */

    /*
     * Where the surface sits inside the window.
     *
     * Activity.onTouchEvent is handed the event the decor view could not
     * deliver to any child, and its coordinates are relative to the WINDOW.
     * The native side treats what it is given as a point on the SURFACE, and
     * the two are not the same origin: the surface is the content area, which
     * begins below the status bar and beside the navigation bar, and moves
     * again whenever the soft keyboard pans the window. Forwarding the window
     * point unchanged therefore offsets every touch by however far the surface
     * has been pushed -- which is a tap landing somewhere it was not made.
     *
     * Re-read per gesture rather than cached: the offset changes with rotation,
     * with the system bars, and with the IME, and none of those notify here.
     */
    private final int[] surfaceOrigin = new int[2];

    private void readSurfaceOrigin()
    {
        if( surfaceView == null )
        {
            surfaceOrigin[0] = 0;
            surfaceOrigin[1] = 0;
            return;
        }
        surfaceView.getLocationInWindow(surfaceOrigin);
    }

    private void touchToSurface(int action, int pointerId, float windowX, float windowY)
    {
        nativeTouch(
                action,
                pointerId,
                (int)(windowX - surfaceOrigin[0]),
                (int)(windowY - surfaceOrigin[1]));
    }

    /*
     * A swipe in from the screen's edge while the bars are hidden.
     *
     * Under immersive-sticky the system shows the transient bars for that
     * swipe AND hands the whole gesture to the app as an ordinary DOWN, MOVEs
     * and UP (Android 12 emulator and Android 5.1, 2026-12-03). Forwarded as
     * it came, the client took it for a drag from the edge: the LEFT button
     * went down where the finger landed and came up where it lifted, and a
     * stone under either end ran (Emotes opened; Tap-to-drop toggled).
     *
     * So a first finger that lands in the edge band while the bars are hidden
     * is held back for a moment. Lifted where it landed, it is a tap and goes
     * through as one (DOWN and UP together: the client clicks where it
     * landed). Kept still for EDGE_HOLD_MS, it is a press and goes through
     * from there (the long press and a slow drag still work). Travelling past
     * the touch slop first, it was the system's swipe: nothing of it reaches
     * the client. A tap on the minimap or the right-column stones, which sit
     * in the band, lands exactly as before.
     */
    private static final long EDGE_HOLD_MS = 150;
    /** The immersive swipe's start band when the system names none (API < 29,
     *  or a navigation mode with no gesture inset on that edge), in dp: the
     *  system's own system_gestures_start_threshold. */
    private static final int EDGE_BAND_DP = 24;
    private boolean edgeHeld;
    private boolean edgeSwallow;
    private int edgePointerId;
    private float edgeDownX;
    private float edgeDownY;
    private final Runnable edgeRelease = new Runnable()
    {
        @Override
        public void run()
        {
            if( !edgeHeld )
                return;
            edgeHeld = false;
            readSurfaceOrigin();
            touchToSurface(TOUCH_DOWN, edgePointerId, edgeDownX, edgeDownY);
        }
    };

    private boolean systemBarsHidden()
    {
        return systemUiVisibility >= 0 && (systemUiVisibility & View.SYSTEM_UI_FLAG_HIDE_NAVIGATION) != 0;
    }

    /** Is this window point inside the band an edge swipe starts from? */
    private boolean inSystemEdgeBand(float x, float y)
    {
        View decor = getWindow().getDecorView();
        int w = decor.getWidth();
        int h = decor.getHeight();
        if( w <= 0 || h <= 0 )
            return false;
        int band = (int)(EDGE_BAND_DP * getResources().getDisplayMetrics().density + 0.5f);
        int left = band, top = band, right = band, bottom = band;
        if( Build.VERSION.SDK_INT >= 29 )
        {
            WindowInsets wi = decor.getRootWindowInsets();
            if( wi != null )
            {
                android.graphics.Insets g = wi.getSystemGestureInsets();
                left = Math.max(left, g.left);
                top = Math.max(top, g.top);
                right = Math.max(right, g.right);
                bottom = Math.max(bottom, g.bottom);
            }
        }
        return x < left || y < top || x >= w - right || y >= h - bottom;
    }

    private void edgeReset()
    {
        edgeHeld = false;
        edgeSwallow = false;
        if( rootLayout != null )
            rootLayout.removeCallbacks(edgeRelease);
    }

    @Override
    public boolean onTouchEvent(MotionEvent event)
    {
        final int action = event.getActionMasked();

        readSurfaceOrigin();

        if( action == MotionEvent.ACTION_DOWN )
        {
            edgeReset();
            surfaceView.requestFocus();
            if( rootLayout != null && systemBarsHidden() && inSystemEdgeBand(event.getX(), event.getY()) )
            {
                edgeHeld = true;
                edgePointerId = event.getPointerId(0);
                edgeDownX = event.getX();
                edgeDownY = event.getY();
                rootLayout.postDelayed(edgeRelease, EDGE_HOLD_MS);
                return true;
            }
        }

        /* The system's swipe: nothing of it is the client's. */
        if( edgeSwallow )
        {
            if( action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL )
            {
                android.util.Log.i("torirs", "touch: edge swipe from " + (int)edgeDownX + "," + (int)edgeDownY
                        + " kept from the game");
                edgeReset();
            }
            return true;
        }

        if( edgeHeld )
        {
            if( action == MotionEvent.ACTION_MOVE )
            {
                int i = event.findPointerIndex(edgePointerId);
                if( i >= 0 )
                {
                    float dx = event.getX(i) - edgeDownX;
                    float dy = event.getY(i) - edgeDownY;
                    float slop = android.view.ViewConfiguration.get(this).getScaledTouchSlop();
                    if( dx * dx + dy * dy > slop * slop )
                    {
                        edgeHeld = false;
                        edgeSwallow = true;
                        rootLayout.removeCallbacks(edgeRelease);
                    }
                }
                return true;
            }
            if( action == MotionEvent.ACTION_CANCEL )
            {
                edgeReset();
                return true;
            }
            /* Lifted where it landed, or a second finger joined: the held
             * press goes through first, from where it landed. */
            rootLayout.removeCallbacks(edgeRelease);
            edgeHeld = false;
            touchToSurface(TOUCH_DOWN, edgePointerId, edgeDownX, edgeDownY);
            if( action == MotionEvent.ACTION_UP )
            {
                touchToSurface(TOUCH_UP, edgePointerId, edgeDownX, edgeDownY);
                return true;
            }
        }

        switch( action )
        {
        case MotionEvent.ACTION_DOWN:
        case MotionEvent.ACTION_POINTER_DOWN:
        {
            int i = event.getActionIndex();
            touchToSurface(TOUCH_DOWN, event.getPointerId(i), event.getX(i), event.getY(i));
            return true;
        }
        case MotionEvent.ACTION_MOVE:
        {
            /*
             * One MotionEvent can carry several fingers AND several historical
             * samples of each -- the digitiser reports faster than the app is
             * called. The history is forwarded too: dropping it turns a smooth
             * drag into a series of jumps, and the gesture policy in C measures
             * distance travelled to decide whether a touch is a tap or a drag.
             */
            final int pointers = event.getPointerCount();
            final int history = event.getHistorySize();
            for( int h = 0; h < history; h++ )
            {
                for( int i = 0; i < pointers; i++ )
                    touchToSurface(TOUCH_MOVE, event.getPointerId(i),
                            event.getHistoricalX(i, h), event.getHistoricalY(i, h));
            }
            for( int i = 0; i < pointers; i++ )
                touchToSurface(TOUCH_MOVE, event.getPointerId(i), event.getX(i), event.getY(i));
            return true;
        }
        case MotionEvent.ACTION_UP:
        case MotionEvent.ACTION_POINTER_UP:
        {
            int i = event.getActionIndex();
            touchToSurface(TOUCH_UP, event.getPointerId(i), event.getX(i), event.getY(i));
            return true;
        }
        case MotionEvent.ACTION_CANCEL:
        {
            /* The gesture was taken over by something else (a system gesture,
             * a notification pull). Every finger is ended as CANCELLED, never
             * as a lift: a lift is a click on whatever is under it. */
            android.util.Log.i("torirs", "touch: ACTION_CANCEL, " + event.getPointerCount() + " finger(s)");
            for( int i = 0; i < event.getPointerCount(); i++ )
                touchToSurface(TOUCH_CANCEL, event.getPointerId(i), event.getX(i), event.getY(i));
            return true;
        }
        default:
            return super.onTouchEvent(event);
        }
    }

    /**
     * A modifier the soft keyboard made up.
     *
     * The dummy input connection turns what the IME commits into KeyEvents,
     * and an IME shifting for a capital sends SHIFT down, the letter, SHIFT up
     * -- or not the up, depending on the keyboard app. The client keeps
     * modifier state per key (the scripts ask keyheld(shift) when they
     * rebuild the inventory: shift held binds the shift-click DROP to every
     * slot), so one lost release turned every later tap on an item into a
     * drop. A virtual keyboard's modifiers mean nothing to the game -- the
     * character it commits already carries its case -- so they stop here.
     * A hardware keyboard (a real device id) keeps its modifiers.
     */
    private static boolean isVirtualModifier(KeyEvent event)
    {
        if( event.getDeviceId() != KeyCharacterMap.VIRTUAL_KEYBOARD )
            return false;
        switch( event.getKeyCode() )
        {
        case KeyEvent.KEYCODE_SHIFT_LEFT:
        case KeyEvent.KEYCODE_SHIFT_RIGHT:
        case KeyEvent.KEYCODE_CTRL_LEFT:
        case KeyEvent.KEYCODE_CTRL_RIGHT:
        case KeyEvent.KEYCODE_ALT_LEFT:
        case KeyEvent.KEYCODE_ALT_RIGHT:
            return true;
        default:
            return false;
        }
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event)
    {
        /*
         * Volume keys are the system's, always. Swallowing them would leave a
         * user unable to change the volume while the client is up, and the
         * client binds nothing to them.
         */
        if( keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN )
            return super.onKeyDown(keyCode, event);
        if( isVirtualModifier(event) )
            return true;

        nativeKey(keyCode, 1, event.getUnicodeChar(event.getMetaState()));
        return true;
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent event)
    {
        if( keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN )
            return super.onKeyUp(keyCode, event);
        if( isVirtualModifier(event) )
            return true;

        nativeKey(keyCode, 0, 0);
        return true;
    }

    /**
     * Called from the native frame thread when the client refuses to boot.
     * @see PlatformAndroid_BootFailed, which is where the reason comes from.
     *
     * The native side has already ended its own thread; all that is left is to
     * put the person back where they can act on the message. That is the boot
     * menu, which shows it and does NOT run its countdown -- booting the same
     * profile again four seconds later would replay the same failure forever.
     *
     * Posted to the UI thread: the caller is the frame thread, and finishing an
     * activity is not its to do.
     */
    /**
     * Open a url in the system browser -- the clientscript openurl command.
     * Called from the frame thread, so the start happens on the UI thread; a
     * url nothing can handle is dropped, as the reference client drops it.
     */
    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void openUrl(final String url)
    {
        runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                try
                {
                    startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
                }
                catch( RuntimeException e )
                {
                    android.util.Log.w("torirs", "unable to open url " + url, e);
                }
            }
        });
    }

    /** The executor of the chrome protocol (platform_android_chrome.c). */
    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public Object chromeSurfaces()
    {
        return chromeSurfaces;
    }

    /**
     * Show the plugin edge tab -- the client's request for its plugin chrome.
     * Called from the frame thread, so the view changes on the UI thread.
     */
    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void showPluginTab()
    {
        runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                if( pluginTab != null )
                    pluginTab.setVisibility(View.VISIBLE);
                placeHideKeyboardButton();
            }
        });
    }

    /**
     * The "Hide keyboard" button beside the plugin tab rather than over it:
     * its end margin is the tab's width while the tab is shown, 0 otherwise.
     * Called on the UI thread when the tab appears or changes width (its
     * cutout inset) and before the button is shown.
     */
    private void placeHideKeyboardButton()
    {
        if( hideKeyboardButton == null || pluginTab == null )
            return;
        FrameLayout.LayoutParams layout = (FrameLayout.LayoutParams)hideKeyboardButton.getLayoutParams();
        int beside = 0;
        if( pluginTab.getVisibility() == View.VISIBLE )
        {
            beside = pluginTab.getWidth();
            /* Not laid out yet (shown this frame): what it will measure. */
            if( beside <= 0 )
            {
                pluginTab.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
                beside = pluginTab.getMeasuredWidth();
            }
        }
        if( layout.getMarginEnd() == beside )
            return;
        layout.setMarginEnd(beside);
        hideKeyboardButton.setLayoutParams(layout);
    }

    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void bootFailed(final String message)
    {
        runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                /* The dev app's boot menu, or the prod app's launcher: each
                 * shows the message and waits for a tap instead of booting
                 * the same failure again. */
                Intent intent = new Intent(ClientActivity.this, NativeLibrary.BOOT_SCREEN);
                intent.putExtra(BootActivity.EXTRA_BOOT_ERROR, message);
                startActivity(intent);
                finish();
            }
        });
    }

    /**
     * Called from the native frame thread. @see PlatformWindow_SetTextInput.
     *
     * Posted to the UI thread rather than acted on directly: every
     * InputMethodManager call must happen there, and the caller is the frame
     * thread.
     */
    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void showSoftKeyboard(final boolean show)
    {
        runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                InputMethodManager imm =
                        (InputMethodManager)getSystemService(Context.INPUT_METHOD_SERVICE);
                if( imm == null || surfaceView == null )
                    return;
                if( show )
                {
                    /* Focus taken again from scratch, and the input session
                     * restarted: after the person hid the keyboard with the
                     * system's Back, InputMethodManager treats a plain show on
                     * the still-focused view as already satisfied and does
                     * nothing -- the dismiss button appeared, the keyboard did
                     * not. Dropping and retaking focus is what makes the next
                     * show a new request. */
                    surfaceView.requestFocus();
                    /* Flags 0, and NOT SHOW_FORCED. A forced show survives
                     * the system Back that the person uses to put the
                     * keyboard away: the IME goes but the window keeps the
                     * space reserved, so the client's safe-area inset never
                     * returned to zero and the whole frame stayed squashed
                     * into the top half of the screen. The focus dance above
                     * is what makes a plain show work again after a Back. */
                    imm.showSoftInput(surfaceView, 0);
                }
                else
                {
                    imm.hideSoftInputFromWindow(surfaceView.getWindowToken(), 0);
                }
                /* The dismiss button exists exactly as long as the thing it
                 * dismisses. */
                if( hideKeyboardButton != null )
                {
                    if( show )
                        placeHideKeyboardButton();
                    hideKeyboardButton.setVisibility(show ? View.VISIBLE : View.GONE);
                }
            }
        });
    }

    /* ---- display --------------------------------------------------------- */

    /**
     * Drawable pixels per 160dpi point, 1..4.
     *
     * Not used to scale the framebuffer -- an Android Surface is already device
     * pixels. It exists for the chrome, which picks which BAKED font size to
     * lay itself out with; a UI authored for 1x pixels on a 3x phone would
     * otherwise come out a third of its intended physical size.
     */
    private int displayDensityBucket()
    {
        DisplayMetrics m = getResources().getDisplayMetrics();
        int bucket = Math.round(m.density);
        if( bucket < 1 )
            bucket = 1;
        if( bucket > 4 )
            bucket = 4;
        return bucket;
    }
}
