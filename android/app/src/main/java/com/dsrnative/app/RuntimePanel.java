package com.dsrnative.app;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.graphics.PixelFormat;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

/** A sampler scoped to one Activity. Only completed reports cross from its worker to the UI. */
final class RuntimePanel {
    private final GameActivity activity;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private HandlerThread thread;
    private Handler worker;
    private EnhancedDialog dialog;
    private UiResearchLab uiLab;
    private TextView detail, overlay, mimicButton;
    private boolean wanted, foreground, pinned, closed;
    private boolean mimicDraft, mimicAttacks, mimicInvader;
    private int hz = 5;
    private volatile int generation;
    private String report = "Nenhuma amostra adquirida.";
    private String lastError = "nenhum";

    RuntimePanel(GameActivity activity, boolean foreground) {
        this.activity = activity;
        this.foreground = foreground;
    }

    void openUiLab() {
        if (closed || !foreground || !activity.developerActive()) return;
        if (uiLab == null) uiLab = new UiResearchLab(activity);
        uiLab.open();
    }

    void openWorld() {
        if(closed||!activity.developerActive())return;
        open();start(false);
    }

    void open() {
        if (closed || dialog != null || !activity.developerActive()) return;
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        body.addView(EnhancedDialog.text(activity, "Compatibilidade: diagnóstico runtime validado apenas no DSR Switch 1.0.0. Outras versões podem não funcionar ou apresentar falhas.", 13, 0xFFFFB49C));
        LinearLayout row = new LinearLayout(activity);
        body.addView(row);
        button(row, "Iniciar", () -> start(false));
        button(row, "Pausar", () -> {
            setMimic(false);
            wanted = false;
            schedule();
        });
        button(row, "Reiniciar", () -> start(true));
        LinearLayout options = new LinearLayout(activity);
        body.addView(options);
        TextView rate = button(options, hz + " Hz", null);
        rate.setOnClickListener(v -> {
            hz = hz == 1 ? 5 : hz == 5 ? 10 : 1;
            rate.setText(hz + " Hz");
            schedule();
        });
        TextView pin = button(options, pinned ? "Ocultar no jogo" : "Exibir no jogo", null);
        pin.setOnClickListener(v -> {
            pinned = !pinned;
            pin.setText(pinned ? "Ocultar no jogo" : "Exibir no jogo");
            updateOverlay();
            render();
        });
        button(options, "Copiar relatório", () -> {
            ClipboardManager clipboard = (ClipboardManager)activity.getSystemService(Context.CLIPBOARD_SERVICE);
            clipboard.setPrimaryClip(ClipData.newPlainText("DSR Runtime 3.2", display()));
            android.widget.Toast.makeText(activity, "Relatório copiado", android.widget.Toast.LENGTH_SHORT).show();
        });
        LinearLayout debugRow = new LinearLayout(activity);
        body.addView(debugRow);
        mimicButton = button(debugRow, mimicLabel(), () -> {
            if(!setMimic(!mimicDraft))return;
            report = "Aguardando próxima amostra.";
            wanted = true;
            schedule();
        });
        if(activity.multiplayer().room!=null)button(debugRow,"Sair da sala",()->{activity.multiplayer().leave();android.widget.Toast.makeText(activity,"Sala encerrada localmente. Aguarde a retirada dos peers antes de spawnar o bot.",android.widget.Toast.LENGTH_LONG).show();});
        LinearLayout roleRow = new LinearLayout(activity);
        body.addView(roleRow);
        TextView role = button(roleRow, mimicInvader ? "Modo: invasor (experimental)" : "Modo: normal", null);
        role.setOnClickListener(v -> {
            if(mimicDraft){android.widget.Toast.makeText(activity,"Desative o Mimic antes de trocar o modo.",android.widget.Toast.LENGTH_SHORT).show();return;}
            mimicInvader=!mimicInvader;
            role.setText(mimicInvader ? "Modo: invasor (experimental)" : "Modo: normal");
        });
        LinearLayout movementRow = new LinearLayout(activity);
        body.addView(movementRow);
        TextView follow = button(movementRow, attackLabel(), null);
        follow.setOnClickListener(v -> {
            if(!activity.developerActive()||activity.multiplayer().room!=null)return;
            mimicAttacks = !mimicAttacks;
            SettingsMenu.nativePlayerMimicAttacks(mimicAttacks);
            follow.setText(attackLabel());
        });
        body.addView(EnhancedDialog.text(activity, "Bot offline independente. Copia a ficha apenas no spawn; vida, posição, equipamentos e efeitos não são espelhados. Repetir ataques é opcional.", 12, SettingsMenu.TEXT));
        body.addView(EnhancedDialog.text(activity,"World Research: com a aquisição ligada, teste portas/alavancas e consulte as transições ObjAct e animações solicitadas no relatório. Somente leitura, inclusive offline.",12,SettingsMenu.TEXT));
        LinearLayout hacRow=new LinearLayout(activity);body.addView(hacRow);
        button(hacRow,"HAC · testar EZ1 (bot)",()->{
            if(!activity.developerActive()||activity.multiplayer().room!=null||!mimicDraft||mimicInvader||mimicAttacks){android.widget.Toast.makeText(activity,"Teste exige bot normal offline, ataques OFF e nenhuma sala.",android.widget.Toast.LENGTH_LONG).show();return;}
            start(false);SettingsMenu.nativeHacTrial();if(dialog!=null)dialog.dismiss();
            android.widget.Toast.makeText(activity,"Teste experimental armado por 8 s. Movimente-se normalmente.",android.widget.Toast.LENGTH_LONG).show();
        });
        body.addView(EnhancedDialog.text(activity,"HAC 0.2: observador e teste de uma transição nativa no bot offline. Faça backup do save antes do teste. O multiplayer continua no backend legacy.",12,SettingsMenu.TEXT));
        detail = EnhancedDialog.text(activity, display(), 14, SettingsMenu.TEXT);
        body.addView(detail);
        dialog = new EnhancedDialog.Builder(activity).setTitle("Runtime · Diagnóstico")
                .setView(body).setPositiveButton("Voltar ao jogo", null).create();
        dialog.setOnDismissListener(d -> { dialog = null; detail = null; mimicButton = null; });
        dialog.show();
    }

    private TextView button(LinearLayout row, String label, Runnable action) {
        TextView view = EnhancedDialog.action(activity, label, false);
        row.addView(view, new LinearLayout.LayoutParams(0, -2, 1));
        if (action != null) view.setOnClickListener(v -> action.run());
        return view;
    }

    private void start(boolean reset) {
        if (reset) {
            report = "Aguardando primeira amostra.";
            lastError = "nenhum";
        }
        wanted = true;
        schedule();
    }

    private String mimicLabel() {
        return mimicDraft ? "Remover bot offline" : "Spawnar bot offline";
    }

    private String attackLabel() {
        return mimicAttacks ? "Reproduzir ataques: ON" : "Reproduzir ataques: OFF";
    }

    private boolean setMimic(boolean enabled) {
        if (enabled && (!activity.developerActive() || activity.multiplayer().room!=null)) {
            android.widget.Toast.makeText(activity,"Spawn offline indisponível: saia da sala multiplayer e confirme o modo desenvolvedor.",android.widget.Toast.LENGTH_LONG).show();return false;
        }
        if (mimicDraft == enabled) return true;
        SettingsMenu.nativePlayerMimicAttacks(mimicAttacks);
        if(enabled && mimicInvader) SettingsMenu.nativePlayerMimicInvader(true);
        else SettingsMenu.nativePlayerMimic(enabled);
        mimicDraft = enabled;
        if (mimicButton != null) mimicButton.setText(mimicLabel());
        return true;
    }

    void foreground(boolean active) {
        foreground = active;
        if (!active && uiLab != null) uiLab.clear();
        if (!active) setMimic(false);
        updateOverlay();
        schedule();
    }

    private void schedule() {
        final int token = ++generation;
        if (worker != null) worker.removeCallbacksAndMessages(null);
        render();
        final boolean enabled=wanted && foreground && !closed && activity.developerActive();
        try { SettingsMenu.nativeWorldDiagnostics(enabled); } catch(RuntimeException|UnsatisfiedLinkError ignored) {}
        if (!enabled) return;
        if (worker == null) {
            thread = new HandlerThread("DSR Runtime Reader", android.os.Process.THREAD_PRIORITY_BACKGROUND);
            thread.start();
            worker = new Handler(thread.getLooper());
        }
        final int period = 1000 / hz;
        final boolean includeMimicDraft = mimicDraft;
        worker.post(new Runnable() {
            long previous, published;
            String error;
            public void run() {
                if (token != generation) return;
                long now = SystemClock.elapsedRealtimeNanos();
                String data;
                boolean running = false;
                try {
                    byte[] bytes = SettingsMenu.nativePlayerSnapshot(includeMimicDraft);
                    String sample = new String(bytes, StandardCharsets.UTF_8);
                    running = sample.startsWith("1\n");
                    int split = sample.indexOf('\n', 2);
                    if (split > 2) error = sample.substring(2, split);
                    data = sample.substring(split + 1);
                } catch (RuntimeException | UnsatisfiedLinkError e) {
                    error = e.toString();
                    data = "Leitura indisponível";
                }
                long cost = SystemClock.elapsedRealtimeNanos() - now;
                if (now - published >= 200_000_000L || published == 0) {
                    String rate = running && previous > 0 && now > previous
                            ? String.format(Locale.ROOT, "%.1f Hz", 1e9 / (now - previous)) : "—";
                    String next = "Aquisição: " + (running ? "ativa" : "aguardando o jogo")
                            + "  ·  " + rate + "  ·  " + cost / 1000 + " µs\n" + data;
                    String latestError = error;
                    ui.post(() -> {
                        if (token != generation) return;
                        report = next;
                        if (latestError != null) lastError = latestError;
                        render();
                    });
                    published = now;
                }
                previous = running ? now : 0;
                if (token == generation) worker.postDelayed(this, running ? period : 1000);
            }
        });
    }

    private String display() {
        String state = wanted ? foreground ? "Ligado" : "Suspenso · última amostra" : "Pausado · última amostra";
        return state + "  ·  alvo " + hz + " Hz\n" + report + "\n"+activity.playerStateReport()+"\nÚltimo erro: " + lastError;
    }

    private void render() {
        if (detail != null) detail.setText(display());
        if (overlay != null) {
            String value = display();
            int end = value.indexOf("\nHeap guest");
            if (end < 0) end = value.indexOf("\nDiagnóstico:");
            overlay.setText(end >= 0 ? value.substring(0, end) : value);
        }
    }

    private void updateOverlay() {
        if (overlay != null && (!foreground || !pinned || closed)) {
            activity.getWindowManager().removeViewImmediate(overlay);
            overlay = null;
        }
        if (overlay != null || !foreground || !pinned || closed) return;
        TextView view = EnhancedDialog.text(activity, "", 10, SettingsMenu.TEXT);
        view.setPadding(8, 4, 8, 4);
        view.setBackground(EnhancedDialog.shape(activity, 0xb0151413, 5, 0));
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(-2, -2,
                WindowManager.LayoutParams.TYPE_APPLICATION_PANEL, WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE, PixelFormat.TRANSLUCENT);
        lp.token = activity.getWindow().getDecorView().getWindowToken();
        lp.gravity = Gravity.CENTER_VERTICAL | Gravity.START;
        activity.getWindowManager().addView(view, lp);
        overlay = view;
    }

    void stopOfflineBot(){
        try {setMimic(false);if(mimicAttacks)SettingsMenu.nativePlayerMimicAttacks(false);} catch(RuntimeException|UnsatisfiedLinkError ignored){}
        mimicDraft=false;mimicAttacks=false;
        if(mimicButton!=null)mimicButton.setText(mimicLabel());
        schedule();
    }
    void revokeDeveloper(){
        if (uiLab != null) uiLab.clear();
        wanted=false;pinned=false;
        stopOfflineBot();
        updateOverlay();schedule();
        if(dialog!=null)dialog.dismiss();
    }

    void close() {
        closed = true;
        foreground(false);
        if (dialog != null) dialog.dismiss();
        if (thread != null) thread.quitSafely();
    }
}
