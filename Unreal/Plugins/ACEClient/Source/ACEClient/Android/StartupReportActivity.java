package com.acecommunity.mobile;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.app.ApplicationExitInfo;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import java.text.DateFormat;
import java.util.Date;

/** Runs independently of the game process so a native startup failure cannot hide its exit history. */
public final class StartupReportActivity extends Activity {
    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        StringBuilder report = new StringBuilder("AC:Unreal Mobile");
        try {
            report.append(' ').append(getPackageManager().getPackageInfo(getPackageName(), 0).versionName);
        } catch (PackageManager.NameNotFoundException ignored) {}
        report.append("\n").append(Build.MANUFACTURER).append(' ').append(Build.MODEL);
        report.append(" · Android ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")");
        ActivityManager manager = getSystemService(ActivityManager.class);
        if (manager != null) {
            report.append("\nOpenGL ES ").append(manager.getDeviceConfigurationInfo().getGlEsVersion());
            report.append(" · Vulkan 1.1 advertised: ").append(
                getPackageManager().hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x00401000));
        }
        if (Build.VERSION.SDK_INT >= 30 && manager != null) {
            appendGameExits(report, manager);
        } else {
            report.append("\nAndroid exit history requires Android 11 or later.");
        }
        final String text = report.toString();
        new AlertDialog.Builder(this).setTitle("Startup report").setMessage(text)
            .setPositiveButton("Copy report", (dialog, which) -> {
                ClipboardManager clipboard = getSystemService(ClipboardManager.class);
                if (clipboard != null) clipboard.setPrimaryClip(ClipData.newPlainText("AC:Unreal startup report", text));
            })
            .setNegativeButton("Close", null)
            .setOnDismissListener(dialog -> finish()).show();
    }

    @android.annotation.TargetApi(30)
    private void appendGameExits(StringBuilder report, ActivityManager manager) {
        int count = 0;
        DateFormat dates = DateFormat.getDateTimeInstance();
        for (ApplicationExitInfo exit : manager.getHistoricalProcessExitReasons(getPackageName(), 0, 32)) {
            if (!getPackageName().equals(exit.getProcessName())) continue;
            report.append("\n\n").append(dates.format(new Date(exit.getTimestamp())))
                .append(" · ").append(exit.getDescription())
                .append("\nReason ").append(exit.getReason()).append(", status ").append(exit.getStatus());
            if (++count == 4) break;
        }
        if (count == 0) report.append("\nNo recent game exits recorded by Android.");
    }
}
