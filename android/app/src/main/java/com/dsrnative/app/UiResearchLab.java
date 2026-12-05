package com.dsrnative.app;

import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/**
 * Developer-only, local visual test harness. This backend is an Android application
 * panel, NOT the guest game's native UI. Never invoke unverified guest addresses.
 * No network, save writes, polling or modifications to the renderer.
 */
final class UiResearchLab {
    private static final String[] TYPES = {"Aviso", "Banner", "Status", "Diálogo (visual)", "Briefing"};
    private static final int[] DURATIONS = {2, 4, 6, 10};
    private final GameActivity activity;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private EnhancedDialog dialog;
    private TextView overlay;
    private int type, duration = 1, generation;
    private String draft = "Um espírito invasor invadiu seu mundo!";
    UiResearchLab(GameActivity activity) { this.activity = activity; }

    void open() {
        if (!allowed() || dialog != null) return;
        clearOverlay();
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        body.addView(EnhancedDialog.text(activity,
            "Backend: prévia visual local · interface original do jogo ainda não validada. Somente este dispositivo.", 12, 0xFFFFB49C));
        body.addView(EnhancedDialog.text(activity, "Tipo de UI", 13, SettingsMenu.TEXT));
        TextView[] choices = new TextView[TYPES.length];
        for (int i = 0; i < TYPES.length; i++) {
            final int index = i;
            choices[i] = EnhancedDialog.action(activity, TYPES[i], false);
            body.addView(choices[i]);
            choices[i].setOnClickListener(v -> {
                type = index;
                updateChoices(choices);
            });
        }
        updateChoices(choices);
        body.addView(EnhancedDialog.text(activity, "Conteúdo da mensagem", 13, SettingsMenu.TEXT));
        EditText input = new EditText(activity);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setSingleLine(false);
        input.setMinLines(2);
        input.setMaxLines(4);
        input.setFilters(new InputFilter[]{new InputFilter.LengthFilter(240)});
        input.setHint("Digite a mensagem personalizada");
        input.setText(draft);
        EnhancedDialog.styleField(input);
        body.addView(input);
        TextView durationButton = EnhancedDialog.action(activity, "Duração: " + DURATIONS[duration] + " s", false);
        body.addView(durationButton);
        durationButton.setOnClickListener(v -> {
            duration = (duration + 1) % DURATIONS.length;
            durationButton.setText("Duração: " + DURATIONS[duration] + " s");
        });
        TextView example = EnhancedDialog.action(activity, "Exemplo de invasão", false);
        example.setOnClickListener(v -> input.setText("Artorias invadiu seu mundo!"));
        body.addView(example);
        dialog = new EnhancedDialog.Builder(activity).setTitle("UI Research · Laboratório")
            .setView(body)
            .setNegativeButton("Cancelar", null)
            .setNeutralButton("Limpar", (d, w) -> clearOverlay())
            .setPositiveButton("Exibir no jogo", (d, w) -> {
                if (!allowed()) return;
                String message = input.getText().toString().trim();
                if (message.isEmpty()) {
                    Toast.makeText(activity, "Digite uma mensagem.", Toast.LENGTH_SHORT).show();
                    return;
                }
                show(type, message, DURATIONS[duration]);
            }).create();
        dialog.setOnDismissListener(d -> {
            draft = input.getText().toString();
            dialog = null;
        });
        GameActivity.showImmersive(dialog);
    }

    private void updateChoices(TextView[] choices) {
        for (int i = 0; i < choices.length; i++) {
            choices[i].setText((i == type ? "●  " : "○  ") + TYPES[i]);
            choices[i].setTextColor(i == type ? SettingsMenu.GOLD : SettingsMenu.TEXT);
        }
    }

    private boolean allowed() {
        return activity.developerActive() && !activity.isFinishing() && !activity.isDestroyed();
    }

    private void show(int kind, String message, int seconds) {
        clearOverlay();
        final int token = generation;
        // Wait briefly for the editor dialog and keyboard to release focus.
        ui.postDelayed(new Runnable() {
            int remaining = 20;
            @Override public void run() {
                if (token != generation || !allowed()) return;
                View decor = activity.getWindow().getDecorView();
                if (!activity.hasWindowFocus() || decor.getWindowToken() == null
                        || decor.getWidth() <= 0 || decor.getHeight() <= 0) {
                    if (--remaining > 0) ui.postDelayed(this, 100);
                    return;
                }
                display(decor, kind, message, seconds, token);
            }
        }, 250);
    }

    private void display(View decor, int kind, String message, int seconds, int token) {
        TextView view = new TextView(activity);
        view.setText(message);
        view.setGravity(Gravity.CENTER);
        view.setTypeface(Typeface.SERIF, kind == 1 ? Typeface.BOLD : Typeface.NORMAL);
        view.setTextColor(kind == 1 ? 0xFFD6B578 : 0xFFEDE1C9);
        view.setTextSize(kind == 1 ? 30 : kind == 2 ? 15 : 18);
        view.setShadowLayer(dp(2), 0, dp(1), 0xFF000000);
        view.setMaxLines(kind == 1 ? 3 : 5);
        view.setEllipsize(TextUtils.TruncateAt.END);
        view.setPadding(dp(18), dp(12), dp(18), dp(12));
        view.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        if (kind == 3 || kind == 4) {
            view.setBackground(EnhancedDialog.shape(activity, 0xEE13110F, 2, 0xFF746044));
        } else {
            view.setBackground(new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT,
                new int[]{0x00101010, 0xE5101010, 0xE5101010, 0x00101010}));
        }
        int width = Math.max(1, Math.min(decor.getWidth() * (kind == 1 ? 9 : 7) / 10, dp(850)));
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(width, -2,
            WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
            WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE,
            PixelFormat.TRANSLUCENT);
        lp.token = decor.getWindowToken();
        lp.gravity = (kind == 2 ? Gravity.TOP : kind == 0 ? Gravity.BOTTOM : Gravity.CENTER_VERTICAL)
            | Gravity.CENTER_HORIZONTAL;
        if (kind == 0 || kind == 2) lp.y = Math.max(dp(24), decor.getHeight() / 5);
        try {
            activity.getWindowManager().addView(view, lp);
            overlay = view;
            view.setAlpha(0f);
            view.animate().alpha(1f).setDuration(180).start();
            ui.postDelayed(() -> {
                if (generation != token || overlay != view) return;
                view.animate().alpha(0f).setDuration(180).withEndAction(() -> {
                    if (generation == token && overlay == view) clearOverlay();
                }).start();
            }, seconds * 1000L);
        } catch (RuntimeException e) {
            android.util.Log.w("DSRNative", "UI Research preview unavailable", e);
            clearOverlay();
        }
    }

    private int dp(float value) {
        return EnhancedDialog.dp(activity, value);
    }

    private void clearOverlay() {
        generation++;
        ui.removeCallbacksAndMessages(null);
        TextView old = overlay;
        overlay = null;
        if (old != null) {
            old.animate().cancel();
            try { activity.getWindowManager().removeViewImmediate(old); }
            catch (IllegalArgumentException ignored) {}
        }
    }

    void clear() {
        clearOverlay();
        if (dialog != null) dialog.dismiss();
    }
}
