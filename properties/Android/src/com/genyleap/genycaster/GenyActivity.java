package com.genyleap.genycaster;

import android.os.Build;
import android.os.Bundle;
import android.animation.ValueAnimator;
import android.view.View;
import android.view.animation.DecelerateInterpolator;
import android.window.SplashScreenView;
import org.qtproject.qt.android.bindings.QtActivity;

/**
 * Owns the Android 12+ system splash until the first presentable Qt frame.
 * Older Android releases continue to use the Qt sticky drawable.
 * All splash state and view operations belong to the Android UI thread.
 */
public final class GenyActivity extends QtActivity {
    private static boolean frameReady;
    private static int exitDuration;
    private View systemSplash;

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        if (Build.VERSION.SDK_INT >= 31) {
            getSplashScreen().setOnExitAnimationListener(splash -> {
                if (isFinishing() || isDestroyed()) {
                    splash.remove();
                    return;
                }
                systemSplash = splash;
                if (frameReady) dismissSystemSplash();
            });
        }
    }

    // Invoked through JNI on the UI thread, after frameSwapped. The system
    // callback may arrive before OR after that frame, so latch readiness.
    public void finishGenyStartup(int duration) {
        frameReady = true;
        exitDuration = Math.max(0, duration);
        if (Build.VERSION.SDK_INT >= 31) dismissSystemSplash();
    }

    private void dismissSystemSplash() {
        if (Build.VERSION.SDK_INT < 31 || systemSplash == null) return;
        final SplashScreenView splash = (SplashScreenView) systemSplash;
        systemSplash = null;
        if (exitDuration == 0 || !ValueAnimator.areAnimatorsEnabled()) {
            splash.remove();
            return;
        }
        splash.animate().alpha(0f)
            .setDuration(exitDuration)
            .setInterpolator(new DecelerateInterpolator())
            .withEndAction(splash::remove)
            .start();
    }

    @Override
    public void onDestroy() {
        if (Build.VERSION.SDK_INT >= 31 && systemSplash != null) {
            ((SplashScreenView) systemSplash).remove();
            systemSplash = null;
        }
        super.onDestroy();
    }
}
