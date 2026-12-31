package com.torirs.client;

import android.app.Activity;
import android.view.View;
import android.widget.FrameLayout;

/**
 * v3's ChromeSurfaces (android/src/main, copied by build.gradle), which makes and paints the handle, the rail and the
 * page of the plugins' window over the game. Only its own package can make one.
 */
public final class PluginSurfaces
{
    public final Object surfaces;

    public PluginSurfaces(Activity activity, FrameLayout root, View game)
    {
        surfaces = new ChromeSurfaces(activity, root, game);
    }

    /** So many rows at the bottom of the game are under the keyboard. */
    public void setKeyboard(int rows)
    {
        ((ChromeSurfaces) surfaces).setKeyboard(rows);
    }
}
