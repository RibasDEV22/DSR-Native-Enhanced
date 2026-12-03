package com.dsrnative.app;

import android.app.Activity;
import android.graphics.PixelFormat;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.TextView;

import java.util.Locale;

/**
 * The FPS counter (settings menu, fps_counter): a small label at the top centre of the screen, in its own
 * transparent window that Android's compositor puts over the game. It counts the frames the game presents (native
 * code) and updates twice a second, so the game's rendering does no extra work for it.
 */
public final class FpsCounter {
    private FpsCounter() {}

    private static final Handler sHandler = new Handler(Looper.getMainLooper());
    private static Panel sView;
    private static long memoryReadAt;
    private static int memoryMb;

    private static final class Panel extends TextView {
        final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
        int[] samples;
        Panel(Activity activity) {
            super(activity);
            line.setColor(0xFFE8C879);
            line.setStrokeWidth(getResources().getDisplayMetrics().density);
        }
        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            if (samples == null || samples.length < 4) return;
            float left = getPaddingLeft(), right = getWidth() - getPaddingRight();
            float bottom = getHeight() - 3 * line.getStrokeWidth();
            float height = getPaddingBottom() - 5 * line.getStrokeWidth();
            float x = left, y = bottom - height * Math.min(samples[2] / 50000f, 1f);
            for (int i = 3; i < samples.length; i++) {
                float nextX = left + (right - left) * (i - 2) / (samples.length - 3);
                float nextY = bottom - height * Math.min(samples[i] / 50000f, 1f);
                canvas.drawLine(x, y, nextX, nextY, line);
                x = nextX;
                y = nextY;
            }
        }
    }
    private static String time(int us) {
        return us > 0 ? String.format(Locale.ROOT, "%.1f", us / 1000.0) : "—";
    }
    private static long sLastFrames, sLastNs;
    private static boolean sWanted, detailed;
    private static int temperature = -1, battery = -1;

    private static final Runnable sTick = new Runnable() {
        @Override
        public void run() {
            if (sView == null) return;
            long frames = SettingsMenu.nativeFrames();
            long now = SystemClock.elapsedRealtimeNanos();
            double rate = sLastNs > 0 && now > sLastNs ? (frames - sLastFrames) * 1e9 / (now - sLastNs) : 0;
            if (!detailed) {
                sView.setText(String.format(Locale.ROOT, "%.0f FPS", rate));
                sLastFrames = frames;
                sLastNs = now;
                sHandler.postDelayed(this, 500);
                return;
            }
            int[] data = SettingsMenu.nativeFrameSamples();
            if (now - memoryReadAt >= 5_000_000_000L || memoryReadAt == 0) {
                // Resident pages include Java, native and mapped memory; sample away from the render thread.
                try (java.io.BufferedReader reader = new java.io.BufferedReader(new java.io.FileReader("/proc/self/status"))) {
                    for (String line; (line = reader.readLine()) != null;) {
                        if (!line.startsWith("VmRSS:")) continue;
                        memoryMb = Integer.parseInt(line.substring(6).trim().split("\\s+")[0]) / 1024;
                        break;
                    }
                } catch (java.io.IOException | NumberFormatException ignored) { memoryMb = 0; }
                android.content.Intent batteryInfo = sView.getContext().registerReceiver(null,
                        new android.content.IntentFilter(android.content.Intent.ACTION_BATTERY_CHANGED));
                if (batteryInfo != null) {
                    temperature = batteryInfo.getIntExtra(android.os.BatteryManager.EXTRA_TEMPERATURE, -1);
                    int level = batteryInfo.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL, -1);
                    int scale = batteryInfo.getIntExtra(android.os.BatteryManager.EXTRA_SCALE, 0);
                    battery = level >= 0 && scale > 0 ? level * 100 / scale : -1;
                }
                memoryReadAt = now;
            }
            if (sLastNs != 0 && now > sLastNs && data != null) {
                double fps = (frames - sLastFrames) * 1e9 / (now - sLastNs);
                int n = data.length - 2;
                String low = "—";
                if (n >= 100) {
                    int[] sorted = java.util.Arrays.copyOfRange(data, 2, data.length);
                    java.util.Arrays.sort(sorted);
                    int count = (n + 99) / 100;
                    long sum = 0;
                    for (int i = n - count; i < n; i++) sum += sorted[i];
                    if (sum > 0) low = String.format(Locale.ROOT, "%.0f", count * 1e6 / sum);
                }
                sView.samples = data;
                String metrics = String.format(Locale.ROOT,
                        "%.0f FPS  ·  1%% low %s  ·  %s ms\nCPU %s  GPU %s ms  ·  RSS %s MiB",
                        fps, low, n > 0 ? time(data[data.length - 1]) : "—",
                        n > 0 ? time(data[1]) : "—", n > 0 ? time(data[0]) : "—",
                        memoryMb > 0 ? Integer.toString(memoryMb) : "—");
                int size = SettingsMenu.nativeOutputSize();
                String power = battery < 0 ? "—" : battery + "%";
                if (temperature >= 0) power += String.format(Locale.ROOT, " %.1f°C", temperature / 10.0);
                sView.setText(metrics + "\n" + (size == 0 ? "—" : (size >>> 16) + "×" + (size & 65535)) + "  ·  🔋 " + power);
                sView.invalidate();
            }
            sLastFrames = frames;
            sLastNs = now;
            sHandler.postDelayed(this, 500);
        }
    };

    /** Shows (on = true) or removes the counter. */
    public static void apply(final Activity activity, final String mode) {
        activity.runOnUiThread(() -> {
            boolean on = "1".equals(mode) || "2".equals(mode);
            if (sView != null && detailed != "2".equals(mode)) remove(activity);
            detailed = "2".equals(mode);
            sWanted = on;
            if (on)
                add(activity, 0);
            else
                remove(activity);
        });
    }

    private static void add(final Activity activity, final int attempt) {
        if (sView != null || !sWanted || activity.isFinishing() || activity.isDestroyed()) return;
        final View decor = activity.getWindow().getDecorView();
        if (decor.getWindowToken() == null) {  // the game's window is not attached yet
            if (attempt < 50) sHandler.postDelayed(() -> add(activity, attempt + 1), 100);
            return;
        }
        final float dp = activity.getResources().getDisplayMetrics().density;
        Panel t = new Panel(activity);
        t.setText("— FPS");
        t.setTextSize(12);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setTextColor(0xFFF2E3B6);
        t.setGravity(Gravity.CENTER);
        t.setPadding(Math.round(8 * dp), Math.round(2 * dp), Math.round(8 * dp), Math.round((detailed ? 17 : 2) * dp));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0x99000000);
        bg.setCornerRadius(6 * dp);
        t.setBackground(bg);
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                PixelFormat.TRANSLUCENT);
        lp.token = decor.getWindowToken();
        // Top centre, between the on-screen - and + buttons (and clear of the game's HUD).
        lp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        lp.y = Math.round(4 * dp);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P)
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        try {
            activity.getWindowManager().addView(t, lp);
            SettingsMenu.nativeOverlay(detailed);
            sView = t;
            sLastNs = 0;
            sHandler.removeCallbacks(sTick);
            sHandler.post(sTick);
        } catch (Exception e) {
            android.util.Log.w("DSRNative", "fps counter: could not add the overlay", e);
        }
    }

    private static void remove(Activity activity) {
        sHandler.removeCallbacks(sTick);
        if (sView == null) return;
        SettingsMenu.nativeOverlay(false);
        try {
            activity.getWindowManager().removeView(sView);
        } catch (Exception e) {
            android.util.Log.w("DSRNative", "fps counter: could not remove the overlay", e);
        }
        sView = null;
    }
}
