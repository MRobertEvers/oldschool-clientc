package com.torirs.client;

import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Build;
import android.util.SparseArray;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.widget.FrameLayout;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.Collections;

/**
 * The Android executor of the chrome protocol (docs/CHROME_PROTOCOL.md).
 *
 * The client says which surfaces should exist and what is painted on them;
 * this class makes each a View over the game, paints the pictures with Canvas,
 * and reports what the finger did. It knows no widget, no list and no scroll:
 * whatever looks like it needs one belongs in the C library.
 *
 * Two threads. The public methods are called from the client's frame thread,
 * by JNI and by name; each hands its arguments to the UI thread and returns.
 * Reports go the other way through nativeReport, which queues them.
 */
final class ChromeSurfaces
{
    /* The protocol's numbers: src/ui/torirs_chrome_protocol.h. */
    private static final int OP_CLIP = 1;
    private static final int OP_FILL = 2;
    private static final int OP_STROKE = 3;
    private static final int OP_LINE = 4;
    private static final int OP_TEXT = 5;
    private static final int OP_IMAGE = 6;

    private static final int WANT_WORDS = 7;
    private static final int ROLE_WINDOW = 4;
    private static final int ROLE_SCREEN = 5;

    private static final int REPORT_OPENED = 2;
    private static final int REPORT_RESIZED = 3;
    private static final int REPORT_REFUSED = 5;
    private static final int REPORT_INPUT = 6;

    private static final int INPUT_MOVE = 1;
    private static final int INPUT_DOWN = 2;
    private static final int INPUT_UP = 3;
    private static final int INPUT_CANCEL = 4;

    private static final int CUTOUT_NONE = 0;
    private static final int CUTOUT_LEFT = 1;
    private static final int CUTOUT_RIGHT = 2;
    private static final int CUTOUT_TOP = 3;
    private static final int CUTOUT_UNKNOWN = 4;

    private final Activity activity;
    private final FrameLayout root;
    private final View game;
    private final SparseArray<Surface> surfaces = new SparseArray<>();
    private final SparseArray<Bitmap> images = new SparseArray<>();
    private final Typeface[] faces = new Typeface[16];
    private int[] lastFacts = new int[0];
    private int keyboard;
    private boolean live;

    private native void nativeReport(
            int message, int id, int kind, int x, int y, int windowX, int windowY, int w, int h,
            int time);

    /** window w and h, dp per 1000, safe left, top, right, bottom, cutout,
     *  keyboard. The rest of the facts are the same on every phone. */
    private native void nativeFacts(int[] facts);

    ChromeSurfaces(Activity activity, FrameLayout root, View game)
    {
        this.activity = activity;
        this.root = root;
        this.game = game;
        game.addOnLayoutChangeListener(new View.OnLayoutChangeListener()
        {
            @Override
            public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or,
                    int ob)
            {
                look();
            }
        });
    }

    /* ---- from the frame thread ------------------------------------------- */

    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void open()
    {
        activity.runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                live = true;
                lastFacts = new int[0];
                look();
            }
        });
    }

    /** The font file of one face. Before any picture that draws in it. */
    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void face(final int face, byte[] ttf)
    {
        /* Typeface reads files only, on the oldest Android this runs on. */
        final File file = new File(activity.getCacheDir(), "chrome_face_" + face + ".ttf");

        try( FileOutputStream out = new FileOutputStream(file) )
        {
            out.write(ttf);
        }
        catch( IOException e )
        {
            throw new IllegalStateException("cannot write the chrome's font " + file, e);
        }
        final Typeface typeface = Typeface.createFromFile(file);
        activity.runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                faces[face] = typeface;
            }
        });
    }

    /** Every wanted surface, WANT_WORDS each: id, role, x, y, w, h, z. */
    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void surfaces(final int[] wants, final String[] titles)
    {
        activity.runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                want(wants, titles);
            }
        });
    }

    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void picture(final int id, final int[] words)
    {
        activity.runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                Surface surface = surfaces.get(id);

                if( surface == null )
                    return;
                surface.words = words;
                surface.invalidate();
            }
        });
    }

    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void image(final int id, int w, int h, int[] argb)
    {
        final Bitmap bitmap = Bitmap.createBitmap(argb, w, h, Bitmap.Config.ARGB_8888);

        activity.runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                images.put(id, bitmap);
                for( int i = 0; i < surfaces.size(); i++ )
                    surfaces.valueAt(i).invalidate();
            }
        });
    }

    @SuppressWarnings("unused") /* invoked by JNI, by name */
    public void close()
    {
        activity.runOnUiThread(new Runnable()
        {
            @Override
            public void run()
            {
                live = false;
                for( int i = 0; i < surfaces.size(); i++ )
                    root.removeView(surfaces.valueAt(i));
                surfaces.clear();
                images.clear();
            }
        });
    }

    /* ---- on the UI thread ------------------------------------------------ */

    /** The soft keyboard now covers this much of the game's bottom. */
    void setKeyboard(int pixels)
    {
        keyboard = pixels;
        look();
    }

    /** Tell the client what the screen is, when that changed. */
    private void look()
    {
        int[] facts = new int[9];

        if( !live || game.getWidth() <= 0 || game.getHeight() <= 0 )
            return;
        facts[0] = game.getWidth();
        facts[1] = game.getHeight();
        facts[2] = Math.round(game.getResources().getDisplayMetrics().density * 1000);
        facts[7] = CUTOUT_NONE;
        if( Build.VERSION.SDK_INT >= 28 )
        {
            WindowInsets insets = game.getRootWindowInsets();
            android.view.DisplayCutout cut = insets == null ? null : insets.getDisplayCutout();

            if( cut != null )
            {
                facts[3] = cut.getSafeInsetLeft();
                facts[4] = cut.getSafeInsetTop();
                facts[5] = cut.getSafeInsetRight();
                facts[6] = cut.getSafeInsetBottom();
                facts[7] = facts[3] > 0 && facts[5] > 0 ? CUTOUT_UNKNOWN
                        : facts[3] > 0 ? CUTOUT_LEFT
                        : facts[5] > 0 ? CUTOUT_RIGHT
                        : facts[4] > 0 ? CUTOUT_TOP
                        : CUTOUT_NONE;
            }
        }
        facts[8] = keyboard;
        if( java.util.Arrays.equals(facts, lastFacts) )
            return;
        lastFacts = facts;
        nativeFacts(facts);
    }

    private void want(int[] wants, String[] titles)
    {
        if( !live )
            return;
        for( int i = surfaces.size() - 1; i >= 0; i-- )
        {
            boolean wanted = false;

            for( int at = 0; at < wants.length; at += WANT_WORDS )
                wanted |= wants[at] == surfaces.keyAt(i);
            if( wanted )
                continue;
            root.removeView(surfaces.valueAt(i));
            surfaces.removeAt(i);
        }
        for( int at = 0, n = 0; at < wants.length; at += WANT_WORDS, n++ )
        {
            int id = wants[at];
            int role = wants[at + 1];
            int w = wants[at + 4];
            int h = wants[at + 5];
            Surface surface = surfaces.get(id);

            /* A phone has one window, and a second Activity stops the game. */
            if( role == ROLE_WINDOW || role == ROLE_SCREEN )
            {
                nativeReport(REPORT_REFUSED, id, 0, 0, 0, 0, 0, 0, 0, 0);
                continue;
            }
            if( surface == null )
            {
                surface = new Surface(activity, id);
                surfaces.put(id, surface);
                root.addView(surface, new FrameLayout.LayoutParams(w, h));
                nativeReport(REPORT_OPENED, id, 0, 0, 0, 0, 0, w, h, 0);
            }
            else if( surface.w != w || surface.h != h )
                nativeReport(REPORT_RESIZED, id, 0, 0, 0, 0, 0, w, h, 0);
            surface.setContentDescription(titles[n]);
            surface.place(wants[at + 2], wants[at + 3], w, h, wants[at + 6]);
        }
    }

    /** One surface: a View that paints the last picture it was given. */
    private final class Surface extends View
    {
        private final int id;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF box = new RectF();
        private final Rect from = new Rect();
        private final int[] gameAt = new int[2];
        private int[] words;
        private int w;
        private int h;

        Surface(Context context, int id)
        {
            super(context);
            this.id = id;
            paint.setSubpixelText(false);
            setClickable(true);
        }

        /**
         * Through the layout, never by translation: the game draws on a
         * SurfaceView below this window, and only a layout pass works out
         * again which parts of the window cover it. A View moved by
         * translation is cut to where it was.
         */
        void place(int x, int y, int w, int h, int z)
        {
            FrameLayout.LayoutParams layout = (FrameLayout.LayoutParams)getLayoutParams();
            int left = game.getLeft() - root.getPaddingLeft() + x;
            int top = game.getTop() - root.getPaddingTop() + y;

            this.w = w;
            this.h = h;
            if( layout.width != w || layout.height != h || layout.leftMargin != left ||
                    layout.topMargin != top )
            {
                layout.gravity = Gravity.TOP | Gravity.LEFT;
                layout.width = w;
                layout.height = h;
                layout.leftMargin = left;
                layout.topMargin = top;
                setLayoutParams(layout);
            }
            setTranslationZ(z);
        }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b)
        {
            super.onLayout(changed, l, t, r, b);
            /* A handle at the edge is dragged along it: that is not the
             * system's Back. */
            if( changed && Build.VERSION.SDK_INT >= 29 )
                setSystemGestureExclusionRects(
                        Collections.singletonList(new Rect(0, 0, r - l, Math.min(b - t, 400))));
        }

        @Override
        protected void onDraw(Canvas canvas)
        {
            int at = 0;
            int clean = canvas.save();

            if( words == null )
                return;
            while( at < words.length )
            {
                int op = words[at] & 0xFF;
                int count = words[at] >>> 8;
                int a = at + 1;

                switch( op )
                {
                case OP_CLIP:
                    canvas.restoreToCount(clean);
                    clean = canvas.save();
                    canvas.clipRect(words[a], words[a + 1], words[a] + Math.max(words[a + 2], 0),
                            words[a + 1] + Math.max(words[a + 3], 0));
                    break;
                case OP_FILL:
                    paint.setStyle(Paint.Style.FILL);
                    paint.setColor(words[a + 5]);
                    round(canvas, a, 0, words[a + 4]);
                    break;
                case OP_STROKE:
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(words[a + 5]);
                    paint.setColor(words[a + 6]);
                    round(canvas, a, words[a + 5] / 2f, words[a + 4]);
                    break;
                case OP_LINE:
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(words[a + 4]);
                    paint.setColor(words[a + 5]);
                    canvas.drawLine(words[a], words[a + 1], words[a + 2], words[a + 3], paint);
                    break;
                case OP_TEXT:
                    text(canvas, a, count);
                    break;
                case OP_IMAGE:
                    image(canvas, a);
                    break;
                default:
                    break;
                }
                at += 1 + count;
            }
            canvas.restoreToCount(clean);
        }

        private void round(Canvas canvas, int a, float inset, float radius)
        {
            box.set(words[a] + inset, words[a + 1] + inset, words[a] + words[a + 2] - inset,
                    words[a + 1] + words[a + 3] - inset);
            if( box.width() <= 0 || box.height() <= 0 )
                return;
            radius = Math.min(radius - inset, Math.min(box.width(), box.height()) / 2f);
            if( radius > 0 )
                canvas.drawRoundRect(box, radius, radius, paint);
            else
                canvas.drawRect(box, paint);
        }

        private void text(Canvas canvas, int a, int count)
        {
            int glyphs = count - 5;
            char[] one = new char[1];

            paint.setStyle(Paint.Style.FILL);
            paint.setTypeface(faces[words[a]]);
            paint.setTextSize(words[a + 1] / 64f);
            paint.setColor(words[a + 4]);
            /* Each glyph where the client measured it. */
            for( int i = 0; i < glyphs; i++ )
            {
                int word = words[a + 5 + i];

                one[0] = (char)(word & 0xFF);
                if( one[0] != ' ' )
                    canvas.drawText(one, 0, 1, words[a + 2] + (word >> 8), words[a + 3], paint);
            }
        }

        private void image(Canvas canvas, int a)
        {
            Bitmap bitmap = images.get(words[a + 4]);

            /* Not here yet: every surface is painted again when it is. */
            if( bitmap == null )
                return;
            from.set(0, 0, bitmap.getWidth(), bitmap.getHeight());
            box.set(words[a], words[a + 1], words[a] + words[a + 2], words[a + 1] + words[a + 3]);
            paint.setFilterBitmap(false);
            paint.setColor(words[a + 5] << 24);
            canvas.drawBitmap(bitmap, from, box, paint);
        }

        @Override
        public boolean onTouchEvent(MotionEvent event)
        {
            int kind;

            switch( event.getActionMasked() )
            {
            case MotionEvent.ACTION_DOWN:
                kind = INPUT_DOWN;
                break;
            case MotionEvent.ACTION_MOVE:
                kind = INPUT_MOVE;
                break;
            case MotionEvent.ACTION_UP:
                kind = INPUT_UP;
                break;
            case MotionEvent.ACTION_CANCEL:
                kind = INPUT_CANCEL;
                break;
            default:
                /* A second finger is nothing here. */
                return true;
            }
            game.getLocationOnScreen(gameAt);
            nativeReport(REPORT_INPUT, id, kind, (int)event.getX(), (int)event.getY(),
                    (int)event.getRawX() - gameAt[0], (int)event.getRawY() - gameAt[1], 0, 0,
                    (int)event.getEventTime());
            return true;
        }

        /** A screen reader's click: a press in the middle. */
        @Override
        public boolean performClick()
        {
            int time = (int)android.os.SystemClock.uptimeMillis();

            super.performClick();
            nativeReport(REPORT_INPUT, id, INPUT_DOWN, w / 2, h / 2, 0, 0, 0, 0, time);
            nativeReport(REPORT_INPUT, id, INPUT_UP, w / 2, h / 2, 0, 0, 0, 0, time);
            return true;
        }
    }
}
