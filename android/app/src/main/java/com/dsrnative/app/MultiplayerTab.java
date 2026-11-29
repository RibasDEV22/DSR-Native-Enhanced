package com.dsrnative.app;

import android.app.AlertDialog;
import android.graphics.Color;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.ArrayAdapter;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/** Native lobby tab, styled with the same controls used in the Enhanced menu. */
final class MultiplayerTab {
    private static final String[] DIFFICULTIES = {"normal", "hard", "very_hard"};
    private final SettingsMenu menu;
    private final GameActivity activity;
    private final MultiplayerClient client;
    private final TextView status, error, character, refresh, create, empty, sessionTitle, leave;
    private final LinearLayout selection, directory, cards, session, roster;
    private final Map<String, RoomCard> roomCards = new LinkedHashMap<>();
    private final Map<String, MemberRow> memberRows = new LinkedHashMap<>();
    private final List<SaveReader.Profile> profiles = new ArrayList<>();

    private boolean reading = true;
    private String profileMessage = "profile_loading";
    private SaveReader.Profile selected;
    private AlertDialog dialog;

    MultiplayerTab(SettingsMenu menu, GameActivity activity, LinearLayout body) {
        this.menu = menu;
        this.activity = activity;
        client = activity.multiplayer();
        menu.section(Strings.t("tab_multiplayer"));
        status = label(body, "", 15, SettingsMenu.GOLD, true);
        error = label(body, "", 14, 0xFFFFB49C, false);

        selection = horizontal(body);
        character = button(selection, Strings.t("profile_loading"), this::pickCharacter);
        character.setEllipsize(TextUtils.TruncateAt.END);
        character.setMaxLines(1);
        character.setLayoutParams(new LinearLayout.LayoutParams(0, -2, 1));
        refresh = button(selection, Strings.t("profile_refresh"), () -> {
            reading = true;
            render();
            menu.requestMultiplayerProfiles(this, true);
        });

        directory = vertical(body);
        create = button(horizontal(directory), Strings.t("mp_create"), this::createDialog);
        label(directory, Strings.t("mp_rooms"), 14, SettingsMenu.GOLD, true);
        empty = label(directory, "", 14, SettingsMenu.DIM, false);
        cards = vertical(directory);

        session = vertical(body);
        sessionTitle = label(session, "", 17, SettingsMenu.GOLD, true);
        roster = vertical(session);
        leave = button(horizontal(session), Strings.t("mp_leave"), client::leave);
        client.attach(this::render);
    }

    void close() {
        if (dialog != null) dialog.dismiss();
        client.detach();
    }

    void showProfiles(SaveReader.Result result) {
        reading = false;
        profiles.clear();
        selected = null;
        for (SaveReader.Profile profile : result.profiles) {
            if (!client.canUse(profile)) continue;
            profiles.add(profile);
            if (profile.slot == client.preferredSlot) selected = profile;
        }
        if (selected == null && !profiles.isEmpty()) selected = profiles.get(0);
        if (selected != null) client.preferredSlot = selected.slot;
        switch (result.status) {
            case OK: profileMessage = "mp_no_identity"; break;
            case CHANGING: profileMessage = "mp_save_changing"; break;
            case INTEGRITY_ERROR: profileMessage = "mp_save_integrity_error"; break;
            default: profileMessage = "profile_" + result.status.name().toLowerCase(Locale.ROOT);
        }
        render();
    }

    private String characterLabel(SaveReader.Profile profile) {
        return Strings.t("profile_slot", profile.slot) + "  ·  " + profile.characterName
                + "  ·  " + Strings.t("profile_level", profile.level);
    }

    private void pickCharacter() {
        if (reading || selected == null || client.room != null) return;
        String[] names = new String[profiles.size()];
        int current = profiles.indexOf(selected);
        for (int i = 0; i < names.length; i++) names[i] = characterLabel(profiles.get(i));
        show(new AlertDialog.Builder(activity).setTitle(Strings.t("mp_character"))
                .setSingleChoiceItems(names, current, (d, index) -> {
                    selected = profiles.get(index);
                    client.preferredSlot = selected.slot;
                    d.dismiss();
                    render();
                }).setNegativeButton(Strings.t("cancel"), null).create());
    }

    private void render() {
        status.setText(Strings.t("mp_status_" + client.status.name().toLowerCase(Locale.ROOT)));
        error.setVisibility(client.error == null ? View.GONE : View.VISIBLE);
        if (client.error != null) error.setText(Strings.t("mp_error_" + client.error));
        boolean inRoom = client.room != null;
        selection.setVisibility(inRoom ? View.GONE : View.VISIBLE);
        directory.setVisibility(inRoom ? View.GONE : View.VISIBLE);
        session.setVisibility(inRoom ? View.VISIBLE : View.GONE);
        character.setText(reading ? Strings.t("profile_loading")
                : selected == null ? Strings.t(profileMessage) : characterLabel(selected));
        enabled(character, !reading && profiles.size() > 1);
        enabled(refresh, !reading);

        if (inRoom) {
            sessionTitle.setText(client.room.name + "  ·  " + summary(client.room));
            leave.setText(Strings.t(isHost() ? "mp_close_room" : "mp_leave"));
            renderMembers();
            return;
        }

        if (!memberRows.isEmpty()) {
            roster.removeAllViews();
            memberRows.clear();
        }
        boolean ready = client.ready() && !reading && selected != null;
        enabled(create, ready);
        empty.setVisibility(client.rooms.isEmpty() ? View.VISIBLE : View.GONE);
        if (client.rooms.isEmpty()) empty.setText(Strings.t(client.ready() ? "mp_empty" : "mp_wait_directory"));

        Map<String, MultiplayerClient.Room> visible = new LinkedHashMap<>();
        for (MultiplayerClient.Room room : client.rooms) visible.put(room.id, room);
        Iterator<Map.Entry<String, RoomCard>> old = roomCards.entrySet().iterator();
        while (old.hasNext()) {
            Map.Entry<String, RoomCard> entry = old.next();
            if (!visible.containsKey(entry.getKey())) {
                cards.removeView(entry.getValue().view);
                old.remove();
            }
        }
        for (MultiplayerClient.Room room : visible.values())
            roomCards.computeIfAbsent(room.id, id -> new RoomCard()).update(room, ready);
    }

    private boolean isHost() {
        for (MultiplayerClient.Member member : client.members)
            if (member.id.equals(client.self)) return "host".equals(member.role);
        return false;
    }

    private void renderMembers() {
        Map<String, MultiplayerClient.Member> present = new LinkedHashMap<>();
        for (MultiplayerClient.Member member : client.members) present.put(member.id, member);
        Iterator<Map.Entry<String, MemberRow>> old = memberRows.entrySet().iterator();
        while (old.hasNext()) {
            Map.Entry<String, MemberRow> entry = old.next();
            if (!present.containsKey(entry.getKey())) {
                roster.removeView(entry.getValue().view);
                old.remove();
            }
        }
        for (MultiplayerClient.Member member : present.values())
            memberRows.computeIfAbsent(member.id, id -> new MemberRow()).update(member);
    }

    private String summary(MultiplayerClient.Room room) {
        String invasions = room.allowInvasion ? (room.invasionOpen ? "mp_invasions_open" : "mp_invasions_busy")
                : "mp_invasions_off";
        return Strings.t("mp_summary", room.count, room.limit, Strings.t("mp_difficulty_" + room.difficulty),
                Strings.t(invasions));
    }

    private final class RoomCard {
        MultiplayerClient.Room room;
        final LinearLayout view = card(cards);
        final TextView title = label(view, "", 16, SettingsMenu.TEXT, true);
        final TextView detail = label(view, "", 13, SettingsMenu.DIM, false);
        final LinearLayout actions = horizontal(view);
        final TextView ally = button(actions, Strings.t("mp_join"), () -> joinDialog(room));
        final TextView invader = button(actions, Strings.t("mp_invade"), () -> {
            MultiplayerClient.Room target = room;
            show(new AlertDialog.Builder(activity).setTitle(Strings.t("mp_confirm_invade"))
                    .setMessage(target.name + "\n\n" + Strings.t("mp_share_identity"))
                    .setPositiveButton(Strings.t("mp_invade"), (d, which) -> client.join(selected, target, null))
                    .setNegativeButton(Strings.t("cancel"), null).create());
        });

        void update(MultiplayerClient.Room room, boolean ready) {
            this.room = room;
            title.setText(room.name);
            detail.setText(summary(room));
            enabled(ally, ready && room.count < room.limit);
            invader.setVisibility(room.allowInvasion ? View.VISIBLE : View.GONE);
            enabled(invader, ready && room.invasionOpen);
        }
    }

    private final class MemberRow {
        MultiplayerClient.Member member;
        final LinearLayout view = horizontal(roster);
        final TextView text = label(view, "", 14, SettingsMenu.TEXT, false);
        final TextView retry = button(view, Strings.t("mp_retry"), () -> client.retry(member));

        MemberRow() {
            text.setLayoutParams(new LinearLayout.LayoutParams(0, -2, 1));
        }

        void update(MultiplayerClient.Member member) {
            this.member = member;
            MultiplayerPeers.State link = client.linkState(member);
            String state = !member.online ? "mp_peer_interrupted" : member.id.equals(client.self) ? "mp_you"
                    : link == null ? "mp_peer_in_room" : "mp_peer_" + link.name().toLowerCase(Locale.ROOT);
            text.setText(member.name + "  ·  " + Strings.t("profile_level", member.level) + "  ·  "
                    + Strings.t("mp_role_" + member.role) + "  ·  " + Strings.t(state));
            retry.setVisibility(link == MultiplayerPeers.State.FAILED ? View.VISIBLE : View.GONE);
            enabled(retry, client.ready() && member.online);
        }
    }

    private void createDialog() {
        if (!client.ready() || selected == null) return;
        LinearLayout form = form();
        EditText name = field(form, "mp_room_name", 48, false);
        EditText password = field(form, "mp_password_hint", 64, true);
        label(form, Strings.t("mp_limit"), 14, SettingsMenu.TEXT, false);
        Spinner limit = spinner(form, new String[]{"2", "3", "4", "5", "6"});
        limit.setSelection(2);
        label(form, Strings.t("mp_difficulty"), 14, SettingsMenu.TEXT, false);
        String[] difficulties = new String[DIFFICULTIES.length];
        for (int i = 0; i < DIFFICULTIES.length; i++) difficulties[i] = Strings.t("mp_difficulty_" + DIFFICULTIES[i]);
        Spinner difficulty = spinner(form, difficulties);
        CheckBox invasions = new CheckBox(activity);
        invasions.setText(Strings.t("mp_allow_invasions"));
        form.addView(invasions);
        label(form, Strings.t("mp_share_identity"), 13, SettingsMenu.DIM, false);
        AlertDialog sheet = inputDialog("mp_create", form, "mp_create");
        sheet.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            if (!client.ready() || selected == null) return;
            String title = name.getText().toString().trim(), pass = password.getText().toString();
            if (title.isEmpty()) { name.setError(Strings.t("mp_room_name")); return; }
            if (!verifyPassword(password, pass)) return;
            client.create(selected, title, pass, 2 + limit.getSelectedItemPosition(),
                    DIFFICULTIES[difficulty.getSelectedItemPosition()], invasions.isChecked());
            sheet.dismiss();
        });
    }

    private void joinDialog(MultiplayerClient.Room room) {
        if (!client.ready() || selected == null) return;
        LinearLayout form = form();
        label(form, room.name, 16, SettingsMenu.GOLD, true);
        EditText password = field(form, "mp_password", 64, true);
        label(form, Strings.t("mp_share_identity"), 13, SettingsMenu.DIM, false);
        AlertDialog sheet = inputDialog("mp_join", form, "mp_join");
        sheet.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            if (!client.ready() || selected == null) return;
            String pass = password.getText().toString();
            if (!verifyPassword(password, pass)) return;
            client.join(selected, room, pass);
            sheet.dismiss();
        });
    }

    private boolean verifyPassword(EditText field, String password) {
        if (password.length() >= 4 && !password.trim().isEmpty()) return true;
        field.setError(Strings.t("mp_password_hint"));
        return false;
    }

    private void show(AlertDialog next) {
        dialog = next;
        next.setOnDismissListener(d -> { if (dialog == next) dialog = null; });
        GameActivity.showImmersive(next);
    }

    private AlertDialog inputDialog(String title, LinearLayout form, String action) {
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(form);
        AlertDialog sheet = new AlertDialog.Builder(activity).setTitle(Strings.t(title)).setView(scroll)
                .setPositiveButton(Strings.t(action), null).setNegativeButton(Strings.t("cancel"), null).create();
        if (sheet.getWindow() != null) sheet.getWindow().setSoftInputMode(
                WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        show(sheet);
        return sheet;
    }

    private EditText field(LinearLayout form, String hint, int max, boolean password) {
        EditText edit = new EditText(activity);
        edit.setHint(Strings.t(hint));
        edit.setInputType(InputType.TYPE_CLASS_TEXT | (password ? InputType.TYPE_TEXT_VARIATION_PASSWORD : 0));
        edit.setFilters(new InputFilter[]{new InputFilter.LengthFilter(max)});
        edit.setSingleLine(true);
        edit.setImeOptions(EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);
        edit.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        edit.setTextColor(Color.WHITE);
        form.addView(edit, new LinearLayout.LayoutParams(-1, -2));
        return edit;
    }

    private Spinner spinner(LinearLayout form, String[] labels) {
        Spinner spinner = new Spinner(activity);
        ArrayAdapter<String> adapter = new ArrayAdapter<>(activity, android.R.layout.simple_spinner_item, labels);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spinner.setAdapter(adapter);
        form.addView(spinner, new LinearLayout.LayoutParams(-1, -2));
        return spinner;
    }

    private LinearLayout form() {
        LinearLayout form = new LinearLayout(activity);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(menu.dp(20), menu.dp(8), menu.dp(20), menu.dp(12));
        return form;
    }

    private LinearLayout card(LinearLayout parent) {
        LinearLayout card = vertical(parent);
        card.setBackground(menu.rounded(SettingsMenu.CARD, 10, 0xFF4A3D22));
        card.setPadding(menu.dp(10), menu.dp(5), menu.dp(10), menu.dp(8));
        LinearLayout.LayoutParams lp = (LinearLayout.LayoutParams) card.getLayoutParams();
        lp.bottomMargin = menu.dp(7);
        return card;
    }

    private LinearLayout vertical(LinearLayout parent) {
        LinearLayout group = new LinearLayout(activity);
        group.setOrientation(LinearLayout.VERTICAL);
        parent.addView(group, new LinearLayout.LayoutParams(-1, -2));
        return group;
    }

    private LinearLayout horizontal(LinearLayout parent) {
        LinearLayout group = new LinearLayout(activity);
        group.setGravity(android.view.Gravity.CENTER_VERTICAL);
        parent.addView(group, new LinearLayout.LayoutParams(-1, -2));
        return group;
    }

    private TextView label(LinearLayout parent, String value, float size, int color, boolean bold) {
        TextView line = menu.text(value, size, color, bold);
        line.setPadding(menu.dp(5), menu.dp(5), menu.dp(5), menu.dp(5));
        parent.addView(line);
        return line;
    }

    private TextView button(LinearLayout parent, String text, Runnable action) {
        TextView button = menu.chip(text, true);
        button.setOnClickListener(v -> action.run());
        parent.addView(button);
        return button;
    }

    private static void enabled(TextView button, boolean enabled) {
        button.setEnabled(enabled);
        button.setFocusable(enabled);
        button.setAlpha(enabled ? 1f : 0.55f);
    }
}
