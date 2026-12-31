package com.torirs.client;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.os.Bundle;
import android.system.Os;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.torirs.v4.MainActivity;

import java.io.File;
import java.io.FileWriter;
import java.io.IOException;

/**
 * What the app's icon opens: sign in to the server, then start the client.
 *
 * The sign-in and the relay are v3's own classes (android/src/prod/java), compiled into this app as they are; they
 * are package-private, so this one is in their package. SignInActivity asks for a password or shows a QR code
 * (RFC 8628), Session keeps the tokens in this app's private storage, and IapTunnel carries the client's plain
 * connections over TLS with the cookies: the game, the cache and the account server's requests. So the native side
 * needs neither TLS nor a cookie.
 *
 * An args.txt in the files directory (phone.sh) starts the client with that instead, without a sign-in.
 */
public final class StartActivity extends Activity
{
    private static final int SIGN_IN = 1;

    private TextView status;
    private LinearLayout buttons;

    @Override
    protected void onCreate(Bundle state)
    {
        super.onCreate(state);
        LinearLayout page = new LinearLayout(this);
        int margin = Math.round(24 * getResources().getDisplayMetrics().density);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(margin, margin, margin, margin);
        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setTextSize(16);
        page.addView(status);
        buttons = new LinearLayout(this);
        buttons.addView(createButton("Retry", this::start));
        buttons.addView(createButton("Sign out", this::signOut));
        page.addView(buttons);
        setContentView(page);
        start();
    }

    private Button createButton(String text, Runnable action)
    {
        Button button = new Button(this);
        button.setText(text);
        button.setOnClickListener(view -> action.run());
        return button;
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data)
    {
        super.onActivityResult(request, result, data);
        if (result == RESULT_OK)
            start();
        else
            finish();
    }

    private void start()
    {
        Session session = Session.get(this);
        File directory = getExternalFilesDir(null);

        if (directory == null)
        {
            showError("This phone's storage is not available.");
            return;
        }
        if (new File(directory, MainActivity.ARGUMENTS).exists())
        {
            startClient(MainActivity.ARGUMENTS);
            return;
        }
        File manifest = new File(directory, "manifests/manifest_latest.ini");
        if (!manifest.canRead())
        {
            showError("The game's files are not on this phone: " + manifest);
            return;
        }
        if (!session.hasIap() || !session.hasGate())
        {
            openSignIn(null);
            return;
        }
        status.setText("Connecting…");
        buttons.setVisibility(View.GONE);
        new Thread(() -> prepareClient(session, manifest), "start").start();
    }

    /** The manifest names the server as a browser reaches it: ProdManifest writes one that names the relay. */
    private void prepareClient(Session session, File latest)
    {
        try
        {
            session.cookieHeader(); /* renews what is about to run out, or throws */
            IapTunnel tunnel = IapTunnel.start(this);
            File manifest = ProdManifest.write(latest, tunnel.port);
            try (FileWriter arguments = new FileWriter(new File(getExternalFilesDir(null), MainActivity.START_ARGUMENTS)))
            {
                arguments.write("--manifest\n" + manifest.getAbsolutePath() + "\n");
            }
            Os.setenv("TORIRS_AUTH_URL", "http://127.0.0.1:" + tunnel.port, true);
            /* The accounts' tokens: not in the files directory, which other apps can read on an old phone. */
            Os.setenv("TORIRS_ACCOUNTS", new File(getFilesDir(), "accounts.ini").getAbsolutePath(), true);
            runOnUiThread(() -> startClient(MainActivity.START_ARGUMENTS));
        }
        catch (Session.SignInRequired e)
        {
            runOnUiThread(() -> openSignIn(e.getMessage()));
        }
        catch (IOException e)
        {
            runOnUiThread(() -> showError("Could not reach the server: " + e.getMessage()));
        }
        catch (Exception e)
        {
            runOnUiThread(() -> showError("The game could not start: " + e.getMessage()));
        }
    }

    private void openSignIn(String reason)
    {
        startActivityForResult(
                new Intent(this, SignInActivity.class).putExtra(SignInActivity.EXTRA_MESSAGE, reason), SIGN_IN);
    }

    private void startClient(String arguments)
    {
        startActivity(new Intent(this, MainActivity.class).putExtra(MainActivity.ARGUMENTS, arguments));
        finish();
    }

    private void signOut()
    {
        new Thread(() ->
        {
            Session.get(this).signOut();
            runOnUiThread(this::start);
        }, "sign out").start();
    }

    private void showError(String text)
    {
        status.setText(text);
        buttons.setVisibility(View.VISIBLE);
    }
}
