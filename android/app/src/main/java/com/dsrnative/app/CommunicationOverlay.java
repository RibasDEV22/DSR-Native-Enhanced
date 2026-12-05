package com.dsrnative.app;

import android.app.Dialog;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.drawable.ColorDrawable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.view.DisplayCutout;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/** Compact controls in the top-left of the game and a modal chat composer. */
final class CommunicationOverlay {
    private final GameActivity activity;
    private final MultiplayerCommunication chat;
    private LinearLayout dock;
    private TextView chatButton, voiceButton;
    private final WindowManager.LayoutParams position = new WindowManager.LayoutParams(
            -2, -2, WindowManager.LayoutParams.TYPE_APPLICATION_SUB_PANEL,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_SPLIT_TOUCH
                    | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
            PixelFormat.TRANSLUCENT);
    private Composer composer;
    private boolean resumed, dockBlocked;
    private TextView preview;
    private String previewRoom, previewChannel;
    private final Runnable expirePreview = this::hidePreview;

    CommunicationOverlay(GameActivity activity, MultiplayerCommunication chat) {
        this.activity = activity;
        this.chat = chat;
        position.gravity = Gravity.TOP | Gravity.LEFT;
        position.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        chat.setListener(this::render, this::showPreview);
    }

    void foreground(boolean resumed) {
        this.resumed = resumed;
        if (!resumed && chat.voiceOn()) chat.setVoice(false);
        render();
    }

    void render() {
        if (!chat.available() && composer != null) composer.dialog.dismiss();
        if (composer != null) composer.render();
        if (!resumed || !activity.hasWindowFocus() || TouchControls.sEditing || !chat.available()) {
            hideDock();
            hidePreview();
            dockBlocked = false;
            return;
        }
        if (preview != null && (!previewRoom.equals(chat.roomId()) || !previewChannel.equals(chat.channel())))
            hidePreview();
        if (dock == null && !dockBlocked) showDock();
        if (dock == null) return;
        chatButton.setText(Strings.t("comm_chat"));
        renderVoice(voiceButton, true);
    }

    private void showDock() {
        View decor = activity.getWindow().getDecorView();
        position.token = decor.getWindowToken();
        if (position.token == null) return;
        WindowInsets insets = decor.getRootWindowInsets();
        DisplayCutout cutout = insets == null ? null : insets.getDisplayCutout();
        position.x = dp(12) + (cutout == null ? 0 : cutout.getSafeInsetLeft());
        position.y = dp(10) + (cutout == null ? 0 : cutout.getSafeInsetTop());
        dock = new LinearLayout(activity);
        chatButton = dockButton("comm_chat", this::openChat);
        voiceButton = dockButton("comm_voice", activity::toggleRoomVoice);
        voiceButton.setText(Strings.t("comm_voice_active"));
        voiceButton.setMinWidth(dp(70));
        int measure = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
        voiceButton.measure(measure, measure);
        voiceButton.setMinWidth(voiceButton.getMeasuredWidth());
        LinearLayout.LayoutParams gap = (LinearLayout.LayoutParams) voiceButton.getLayoutParams();
        gap.leftMargin = dp(6);
        dock.measure(measure, measure);
        position.y = TouchControls.chatDockY(position.x, position.y, dock.getMeasuredWidth(), dock.getMeasuredHeight(), dp(5));
        if (position.y < 0) {
            dock = null;
            dockBlocked = true;
            return;
        }
        try {
            activity.getWindowManager().addView(dock, position);
        } catch (WindowManager.BadTokenException closing) {
            dock = null;
        }
    }

    private void showPreview(MultiplayerCommunication.Message message) {
        if (!resumed || !activity.hasWindowFocus() || composer != null || TouchControls.sEditing || !chat.available())
            return;
        if (preview == null && !attachPreview()) return;
        previewRoom = chat.roomId();
        previewChannel = chat.channel();
        preview.setText(message.author + "  ·  " + message.text);
        preview.removeCallbacks(expirePreview);
        preview.postDelayed(expirePreview, 6500);
    }

    private boolean attachPreview() {
        View decor = activity.getWindow().getDecorView();
        if (decor.getWindowToken() == null || decor.getHeight() <= 0) return false;
        int width = Math.min(dp(232), decor.getWidth() / 4);
        if (width <= 0) return false;
        TextView line = EnhancedDialog.text(activity, "", 13, SettingsMenu.TEXT);
        line.setMaxLines(2);
        line.setEllipsize(TextUtils.TruncateAt.END);
        line.setPadding(dp(8), dp(4), dp(8), dp(4));
        line.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        line.setBackground(EnhancedDialog.shape(activity, 0x88151413, 6, 0));
        line.setShadowLayer(dp(2), 0, dp(1), Color.BLACK);
        int height = line.getPaddingTop() + line.getPaddingBottom() + line.getLineHeight() * 2 + dp(4);
        int top = decor.getHeight() / 4;
        if (dock != null) top = Math.max(top, position.y + dock.getMeasuredHeight() + dp(6));
        int left = position.x > 0 ? position.x : dp(12);
        int y = TouchControls.chatDockY(left, top, width, height, dp(5));
        if (y < 0 || y + height > decor.getHeight() / 2) return false;

        WindowManager.LayoutParams params = new WindowManager.LayoutParams(width, -2,
                WindowManager.LayoutParams.TYPE_APPLICATION_SUB_PANEL,
                WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN, PixelFormat.TRANSLUCENT);
        params.token = decor.getWindowToken();
        params.gravity = Gravity.TOP | Gravity.LEFT;
        params.layoutInDisplayCutoutMode = position.layoutInDisplayCutoutMode;
        params.x = left;
        params.y = y;
        try {
            activity.getWindowManager().addView(line, params);
            preview = line;
            return true;
        } catch (WindowManager.BadTokenException closing) {
            return false;
        }
    }

    private void hidePreview() {
        if (preview == null) return;
        preview.removeCallbacks(expirePreview);
        activity.getWindowManager().removeViewImmediate(preview);
        preview = null;
        previewRoom = null;
        previewChannel = null;
    }

    private TextView dockButton(String label, Runnable action) {
        TextView button = EnhancedDialog.action(activity, Strings.t(label), false);
        MenuIcons.apply(button,"comm_chat".equals(label)?"chat":"mic");
        button.setFocusable(false);
        button.setMinHeight(dp(44));
        button.setTextSize(13);
        button.setOnClickListener(v -> action.run());
        dock.addView(button, new LinearLayout.LayoutParams(-2, -2));
        return button;
    }

    private void hideDock() {
        if (dock == null) return;
        activity.getWindowManager().removeViewImmediate(dock);
        dock = null;
        chatButton = null;
        voiceButton = null;
    }

    void reposition() {
        hidePreview();
        hideDock();
        dockBlocked = false;
        render();
    }

    void close() {
        chat.setListener(null, null);
        hidePreview();
        if (composer != null) composer.dialog.dismiss();
        hideDock();
    }

    void openChat() {
        if (!chat.available() || composer != null || activity.isFinishing()) return;
        hidePreview();
        TouchControls.releaseForMenu();
        composer = new Composer();
        composer.show();
    }

    void openPreferences() {
        LinearLayout items = new LinearLayout(activity);
        items.setOrientation(LinearLayout.VERTICAL);
        addPreference(items, "comm_coop_option", MultiplayerCommunication.COOP_ON_INVASION);
        addPreference(items, "comm_invader_option", MultiplayerCommunication.INVADERS_ONLY);
        EnhancedDialog dialog = new EnhancedDialog.Builder(activity).setTitle(Strings.t("comm_settings"))
                .setView(items).setPositiveButton(Strings.t("close"), null).create();
        GameActivity.showImmersive(dialog);
    }

    private void addPreference(LinearLayout parent, String key, int option) {
        TextView button = EnhancedDialog.action(activity, preference(key, option), false);
        LinearLayout.LayoutParams layout = new LinearLayout.LayoutParams(-1, -2);
        layout.bottomMargin = dp(6);
        parent.addView(button, layout);
        button.setOnClickListener(v -> {
            chat.toggleOption(option);
            button.setText(preference(key, option));
        });
    }

    private String preference(String key, int option) {
        return Strings.t(key) + "  ·  " + Strings.t(chat.option(option) ? "comm_on" : "comm_off");
    }

    private void renderVoice(TextView button, boolean compact) {
        boolean on = chat.voiceOn();
        button.setText(Strings.t(on ? (compact ? "comm_voice_active" : "comm_voice_leave")
                : (compact ? "comm_voice" : "comm_voice_join")));
        button.setContentDescription(Strings.t(on ? "comm_voice_leave" : "comm_voice_join"));
        button.setTextColor(on ? 0xFFB3CC87 : SettingsMenu.TEXT);
        button.setCompoundDrawableTintList(button.getTextColors());
        setEnabled(button, on || chat.ready());
    }

    private static void setEnabled(View view, boolean enabled) {
        if (view.isEnabled() != enabled) {
            view.setEnabled(enabled);
            view.setAlpha(enabled ? 1f : .55f);
        }
    }

    private int dp(float value) { return EnhancedDialog.dp(activity, value); }

    private final class Composer {
        final Dialog dialog = new Dialog(activity);
        final TextView title, status, voice, send;
        final ScrollView transcript;
        final LinearLayout rows;
        final EditText draft;
        String displayedChannel;
        List<MultiplayerCommunication.Message> displayedMessages = new ArrayList<>();

        Composer() {
            dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
            LinearLayout panel = new LinearLayout(activity);
            panel.setOrientation(LinearLayout.VERTICAL);
            panel.setPadding(dp(12), dp(8), dp(12), dp(10));
            panel.setBackground(EnhancedDialog.shape(activity, 0xF2151413, 12, 0xFF75603B));
            panel.setFocusableInTouchMode(true);
            LinearLayout header = new LinearLayout(activity);
            header.setGravity(Gravity.CENTER_VERTICAL);
            panel.addView(header);
            title = EnhancedDialog.text(activity, "", 18, SettingsMenu.GOLD);
            header.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
            voice = EnhancedDialog.action(activity, "", false);
            MenuIcons.apply(voice,"mic");
            voice.setOnClickListener(v -> activity.toggleRoomVoice());
            header.addView(voice);
            TextView close = EnhancedDialog.action(activity, Strings.t("close"), false);
            MenuIcons.apply(close,"close");
            close.setOnClickListener(v -> dialog.dismiss());
            LinearLayout.LayoutParams closeLayout = new LinearLayout.LayoutParams(-2, -2);
            closeLayout.leftMargin = dp(6);
            header.addView(close, closeLayout);

            status = EnhancedDialog.text(activity, "", 12, SettingsMenu.DIM);
            panel.addView(status);
            transcript = new ScrollView(activity);
            transcript.setFillViewport(true);
            rows = new LinearLayout(activity);
            rows.setOrientation(LinearLayout.VERTICAL);
            transcript.addView(rows);
            LinearLayout.LayoutParams scrollLayout = new LinearLayout.LayoutParams(-1, 0, 1);
            scrollLayout.topMargin = dp(6);
            panel.addView(transcript, scrollLayout);

            LinearLayout compose = new LinearLayout(activity);
            compose.setGravity(Gravity.CENTER_VERTICAL);
            panel.addView(compose);
            draft = new EditText(activity);
            draft.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
            draft.setSingleLine(true);
            draft.setImeOptions(EditorInfo.IME_ACTION_SEND | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
            draft.setFilters(new InputFilter[]{new InputFilter.LengthFilter(MultiplayerCommunication.MAX_TEXT)});
            draft.setHint(Strings.t("comm_placeholder"));
            EnhancedDialog.styleField(draft);
            compose.addView(draft, new LinearLayout.LayoutParams(0, -2, 1));
            send = EnhancedDialog.action(activity, Strings.t("comm_send"), true);
            MenuIcons.apply(send,"send");
            send.setOnClickListener(v -> send());
            LinearLayout.LayoutParams sendLayout = new LinearLayout.LayoutParams(-2, -2);
            sendLayout.leftMargin = dp(6);
            compose.addView(send, sendLayout);
            draft.setOnEditorActionListener((v, action, event) -> {
                if (action != EditorInfo.IME_ACTION_SEND) return false;
                if (send.isEnabled()) send();
                return true;
            });

            dialog.setContentView(panel);
            dialog.setCanceledOnTouchOutside(true);
            dialog.setOnDismissListener(d -> {
                if (composer == this) composer = null;
            });
            dialog.setOnKeyListener((d, key, event) -> {
                if (key == KeyEvent.KEYCODE_BUTTON_B || key == KeyEvent.KEYCODE_ESCAPE) {
                    if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) dialog.dismiss();
                    return true;
                }
                if (key != KeyEvent.KEYCODE_BUTTON_A) return false;
                if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                    View focused = dialog.getCurrentFocus();
                    if (focused == draft) activity.getSystemService(InputMethodManager.class)
                            .showSoftInput(draft, InputMethodManager.SHOW_IMPLICIT);
                    else if (focused != null) focused.performClick();
                }
                return true;
            });
            panel.requestFocus();
            Window window = dialog.getWindow();
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.clearFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
            window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                    | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
            window.setGravity(Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        }

        void show() {
            render();
            GameActivity.showImmersive(dialog);
            android.util.DisplayMetrics screen = activity.getResources().getDisplayMetrics();
            dialog.getWindow().setLayout(Math.min(screen.widthPixels - dp(24), dp(480)),
                    Math.min((int) (screen.heightPixels * .72f), dp(244)));
        }

        void render() {
            if (!chat.available()) return;
            String channel = chat.channel();
            boolean channelChanged = !channel.equals(displayedChannel);
            if (channelChanged) {
                draft.setText("");
                displayedChannel = channel;
                title.setText(Strings.t("comm_channel_" + channel));
            }
            int count = chat.connected();
            boolean ready = chat.ready();
            String notice = chat.notice();
            status.setText(notice != null ? Strings.t(notice)
                    : !ready ? Strings.t("comm_reconnecting")
                    : count > 0 ? Strings.t("comm_connected", count)
                    : Strings.t(chat.contacts() == 0 ? "comm_alone"
                            : chat.connecting() ? "comm_connecting" : "comm_link_failed"));
            setEnabled(send, ready && count > 0);
            renderVoice(voice, false);

            List<MultiplayerCommunication.Message> messages = new ArrayList<>();
            for (MultiplayerCommunication.Message message : chat.messages()) messages.add(message);
            if (!channelChanged && displayedMessages.equals(messages)) return;
            boolean atBottom = channelChanged || !transcript.canScrollVertically(1);
            int retainedFrom = channelChanged || messages.isEmpty() ? -1 : displayedMessages.indexOf(messages.get(0));
            int retainedCount = 0;
            if (retainedFrom < 0) rows.removeAllViews();
            else {
                rows.removeViews(0, retainedFrom);
                retainedCount = displayedMessages.size() - retainedFrom;
            }
            displayedMessages = messages;
            for (int i = retainedCount; i < messages.size(); i++) {
                MultiplayerCommunication.Message message = messages.get(i);
                TextView row = EnhancedDialog.text(activity, message.author + "  ·  " + message.text, 14, SettingsMenu.TEXT);
                row.setPadding(0, dp(3), 0, dp(3));
                rows.addView(row);
            }
            if (atBottom) transcript.post(() -> transcript.scrollTo(0, rows.getHeight()));
        }

        void send() {
            String input = draft.getText().toString();
            if (input.trim().isEmpty()) return;
            chat.sendText(input, delivered -> {
                if (composer != this) return;
                if (delivered && input.contentEquals(draft.getText())) draft.setText("");
                if (!delivered) status.setText(Strings.t("comm_send_failed"));
            });
        }
    }
}
