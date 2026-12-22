package com.acecommunity.mobile;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.SharedPreferences;
import android.os.Build;
import android.util.Log;
import java.nio.charset.StandardCharsets;
import java.util.UUID;

/** Learns only from native exits during renderer startup on this installation. */
public final class PhoneRendererStartup {
    private static final int VULKAN = 1, OPENGL = 2;
    private final Activity activity;
    private final boolean manual;
    private final SharedPreferences prefs;
    private String key;
    private int failed;
    private int attempted;
    public final boolean forceGL;
    public final boolean warnBeforeRetry;
    public final boolean unsupported;

    public PhoneRendererStartup(Activity activity, String es, String driver, boolean manual) {
        this.activity = activity;
        this.manual = manual;
        prefs = activity.getSharedPreferences("renderer_startup", Activity.MODE_PRIVATE);
        if (Build.VERSION.SDK_INT >= 30 && !manual) {
            try {
                long installed = activity.getPackageManager().getPackageInfo(activity.getPackageName(), 0).lastUpdateTime;
                key = UUID.nameUUIDFromBytes((installed + "/" + Build.FINGERPRINT + "/" + driver)
                    .getBytes(StandardCharsets.UTF_8)).toString();
                failed = key.equals(prefs.getString("key", "")) ? prefs.getInt("failed", 0) : 0;
                readLastExit();
            } catch (Exception e) {
                Log.w("ACRenderer", "Startup history unavailable", e);
            }
        }
        boolean vulkan = activity.getPackageManager().hasSystemFeature("android.hardware.vulkan.version", 0x00401000);
        boolean gl = es != null && es.matches("(?:3\\.[2-9][0-9]*|[4-9]\\.[0-9]+)");
        boolean oldGL = es != null && es.matches("(?:[12]\\.[0-9]+|3\\.[01])");
        unsupported = oldGL && (manual || !vulkan);
        // Preserve the engine's per-GPU Vulkan allow/deny rules for the normal launch.
        forceGL = manual || (gl && (!vulkan || failed == VULKAN));
        warnBeforeRetry = !manual && failed != 0 && !(failed == VULKAN && gl);
        Log.i("ACRenderer", "Graphics startup: " + (forceGL ? "OpenGL" : "device profile")
            + ", ES=" + es + ", Vulkan1.1=" + vulkan + ", previous failures=" + failed);
    }

    @android.annotation.TargetApi(30)
    private void readLastExit() {
        ActivityManager am = activity.getSystemService(ActivityManager.class);
        for (ApplicationExitInfo exit : am.getHistoricalProcessExitReasons(activity.getPackageName(), 0, 16)) {
            if (!activity.getPackageName().equals(exit.getProcessName())) continue;
            byte[] summary = exit.getProcessStateSummary();
            if (summary != null && exit.getReason() == ApplicationExitInfo.REASON_CRASH_NATIVE) {
                String marker = new String(summary, StandardCharsets.UTF_8);
                if (marker.equals(key + "/Vulkan")) saveFailed(failed | VULKAN);
                if (marker.equals(key + "/OpenGL")) saveFailed(failed | OPENGL);
            }
            break;
        }
    }

    private void saveFailed(int value) {
        if (value == failed) return;
        failed = value;
        prefs.edit().putString("key", key).putInt("failed", value).apply();
    }

    public void graphicsPhase(int phase) {
        if (Build.VERSION.SDK_INT < 30 || manual || key == null) return;
        try {
            ActivityManager am = activity.getSystemService(ActivityManager.class);
            if (phase == 0) {
                am.setProcessStateSummary(null);
                // A successful default retry ends the recovery cycle. A successful
                // GL fallback must retain the Vulkan failure for the next launch.
                saveFailed(attempted == VULKAN ? 0 : failed & ~attempted);
                Log.i("ACRenderer", "First game frame completed");
            } else {
                attempted = phase;
                String marker = key + (phase == VULKAN ? "/Vulkan" : "/OpenGL");
                am.setProcessStateSummary(marker.getBytes(StandardCharsets.UTF_8));
                Log.i("ACRenderer", "Starting " + (phase == VULKAN ? "Vulkan" : "OpenGL"));
            }
        } catch (RuntimeException e) {
            Log.w("ACRenderer", "Could not record graphics startup phase", e);
        }
    }
}
