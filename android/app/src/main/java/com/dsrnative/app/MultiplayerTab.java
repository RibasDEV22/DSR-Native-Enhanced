package com.dsrnative.app;

import android.text.InputFilter;
import android.text.InputType;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/** Native lobby tab, styled with the same controls used in the Enhanced menu. */
final class MultiplayerTab {
    private static final String[] DIFFICULTIES = {"normal", "hard", "very_hard"};
    private final SettingsMenu menu;
    private final GameActivity activity;
    private final MultiplayerClient client;
    private final TextView status, error, character, refresh, create, empty, sessionTitle, leave, createConfirm, formError, roomCount;
    private final TextView onlineCount, normalCount, invaderCount;
    private final LinearLayout selection, directory, cards, session, roster, createPanel, lobby;
    private final EditText roomName, roomPassword;
    private final Selector limit, difficulty;
    private final TextView country,lanModeButton,lanDirect;
    private final LinearLayout serverMural;
    private final TextView serverList, bestServer, serversButton, lanDiscoveryNote;
    private final TextView lanNote;
    private String countryCode="";
    private boolean countryManual;
    private final TextView invasions;
    private boolean allowInvasion, creating;
    private String restoreKey;
    private final LinearLayout historyPanel, historyRows;
    private final TextView sessionDetails, openChat;
    private String historySignature = "";
    private final Map<String, RoomCard> roomCards = new LinkedHashMap<>();
    private final Map<String, MemberRow> memberRows = new LinkedHashMap<>();

    private boolean reading = true;
    private String profileMessage = "profile_loading";
    private SaveReader.Profile selected;
    private EnhancedDialog dialog;

    MultiplayerTab(SettingsMenu menu, GameActivity activity, LinearLayout body) {
        this.menu = menu;
        this.activity = activity;
        client = activity.multiplayer();
        LinearLayout header = horizontal(body);
        LinearLayout heading = vertical(header);
        heading.setLayoutParams(new LinearLayout.LayoutParams(0, -2, 1));
        label(heading, Strings.t("tab_multiplayer"), 21, SettingsMenu.GOLD, true);
        status = label(heading, "", 13, SettingsMenu.DIM, false);
        button(header, Strings.t("comm_settings"), activity.communicationOverlay()::openPreferences);

        LinearLayout presence = card(body);
        LinearLayout counts = horizontal(presence);
        onlineCount = presenceCounter(counts, "mp_presence_online", 0xFFB3CC87);
        normalCount = presenceCounter(counts, "mp_presence_normal", SettingsMenu.TEXT);
        invaderCount = presenceCounter(counts, "mp_presence_invaders", 0xFFFF9D91);

        label(body, "Compatibilidade: multiplayer validado apenas no DSR Switch 1.0.0. Outras versões podem não funcionar ou apresentar falhas.", 13, 0xFFFFB49C, false);

        selection = card(body);
        LinearLayout top = horizontal(selection);
        LinearLayout identity = vertical(top);
        identity.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
        label(identity, Strings.t("mp_character"), 12, SettingsMenu.DIM, false);
        character = label(identity, "", 15, SettingsMenu.TEXT, true);
        character.setMaxLines(3);
        refresh = button(top, Strings.t("profile_refresh"), () -> {
            reading = true;
            selected = null;
            render();
            menu.requestMultiplayerProfiles(this, true);
        });
        create = primary(top, Strings.t("mp_create"), this::openCreate);
        error = label(body, "", 14, 0xFFFFB49C, false);

        lobby = horizontal(body);
        lobby.setGravity(android.view.Gravity.TOP);
        directory = card(lobby);
        directory.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
        LinearLayout directoryHeader=horizontal(directory);
        TextView directoryTitle=label(directoryHeader,Strings.t("mp_rooms"),18,SettingsMenu.GOLD,true);
        MenuIcons.apply(directoryTitle,"multiplayer");
        directoryTitle.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
        roomCount=label(directoryHeader,"",13,SettingsMenu.DIM,false);
        LinearLayout networkMode=horizontal(directory);
        lanModeButton=button(networkMode,"",()->{clearForm();client.setLanMode(!client.lanMode());render();});
        MenuIcons.apply(lanModeButton,"globe");
        lanDirect=button(networkMode,Strings.t("lan_direct_ip"),this::showLanAddress);
        lanDiscoveryNote=label(directory,Strings.t("lan_discovery_note"),12,SettingsMenu.DIM,false);
        empty = label(directory, "", 15, SettingsMenu.DIM, false);
        empty.setGravity(android.view.Gravity.CENTER);
        empty.setMinHeight(menu.dp(120));
        cards = vertical(directory);

        createPanel = card(lobby);
        LinearLayout.LayoutParams side = new LinearLayout.LayoutParams(0,-2,1);
        side.leftMargin=menu.dp(10);
        createPanel.setLayoutParams(side);
        createPanel.setVisibility(View.GONE);
        lobby.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->{
            int width=r-l;
            if(width<=0)return;
            boolean stacked=width<menu.dp(570);
            int orientation=stacked?LinearLayout.VERTICAL:LinearLayout.HORIZONTAL;
            if(lobby.getOrientation()!=orientation){
                lobby.setOrientation(orientation);
                directory.setLayoutParams(new LinearLayout.LayoutParams(stacked?-1:0,-2,stacked?0:1));
                LinearLayout.LayoutParams layout=new LinearLayout.LayoutParams(stacked?-1:0,-2,stacked?0:1);
                layout.leftMargin=stacked?0:menu.dp(10);
                layout.topMargin=stacked?menu.dp(8):0;
                createPanel.setLayoutParams(layout);
            }
        });
        label(createPanel, Strings.t("mp_create"), 18, SettingsMenu.GOLD, true);
        label(createPanel, Strings.t("mp_room_name"), 13, SettingsMenu.GOLD, false);
        roomName = field(createPanel,"mp_room_name",48,false);
        label(createPanel, Strings.t("mp_password"), 13, SettingsMenu.GOLD, false);
        roomPassword = field(createPanel,"mp_password_hint",64,true);
        LinearLayout options=horizontal(createPanel);
        LinearLayout left=vertical(options),right=vertical(options);
        left.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
        LinearLayout.LayoutParams rp=new LinearLayout.LayoutParams(0,-2,1);
        rp.leftMargin=menu.dp(8);right.setLayoutParams(rp);
        label(left,Strings.t("mp_limit_short"),13,SettingsMenu.GOLD,false);
        limit=new Selector(left,new String[]{"2","3","4","5","6"},2);
        label(right,Strings.t("mp_difficulty"),13,SettingsMenu.GOLD,false);
        String[] difficulties=new String[DIFFICULTIES.length];
        for(int i=0;i<difficulties.length;i++)difficulties[i]=Strings.t("mp_difficulty_"+DIFFICULTIES[i]);
        difficulty=new Selector(right,difficulties,0);
        lanNote=label(createPanel,Strings.t("lan_coop_note"),12,SettingsMenu.DIM,false);
        label(createPanel,Strings.t("net_country"),13,SettingsMenu.GOLD,false);
        country=button(createPanel,"",this::showCountryPicker);
        MenuIcons.apply(country,"globe");
        countryCode=client.suggestedCountry();paintCountry();
        label(createPanel,Strings.t("net_country_hint"),12,SettingsMenu.DIM,false);
        invasions=button(createPanel,"",()->{allowInvasion=!allowInvasion;paintInvasion();});
        paintInvasion();
        label(createPanel,Strings.t("mp_share_identity"),12,SettingsMenu.DIM,false);
        formError=label(createPanel,"",13,0xFFFFB49C,false);
        formError.setVisibility(View.GONE);
        LinearLayout actions=horizontal(createPanel);
        TextView cancel=button(actions,Strings.t("cancel"),()->{clearForm();render();});
        cancel.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
        createConfirm=primary(actions,Strings.t("mp_create"),this::submitCreate);
        createConfirm.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));

        serverMural=card(body);
        LinearLayout serverHeader=horizontal(serverMural);
        TextView serverTitle=label(serverHeader,Strings.t("net_servers"),18,SettingsMenu.GOLD,true);
        MenuIcons.apply(serverTitle,"server");
        serverTitle.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
        serversButton=button(serverHeader,Strings.t("net_servers_refresh"),client::refreshRelayServers);
        bestServer=label(serverMural,"",15,0xFFB3CC87,true);
        serverList=label(serverMural,"",13,SettingsMenu.TEXT,false);
        serverList.setLineSpacing(menu.dp(4),1f);
        label(serverMural,Strings.t("net_servers_hint"),12,SettingsMenu.DIM,false);
        historyPanel=card(body);
        label(historyPanel,Strings.t("mp_history"),18,SettingsMenu.GOLD,true);
        historyRows=vertical(historyPanel);
        session=card(body);
        sessionTitle = label(session, "", 20, SettingsMenu.GOLD, true);
        sessionDetails = label(session, "", 13, SettingsMenu.DIM, false);
        LinearLayout sessionActions = horizontal(session);
        openChat = primary(sessionActions, Strings.t("comm_chat"), activity.communicationOverlay()::openChat);
        leave = button(sessionActions, Strings.t("mp_leave"), client::leave);
        LinearLayout.LayoutParams leaveLayout = (LinearLayout.LayoutParams) leave.getLayoutParams();
        leaveLayout.leftMargin = menu.dp(8);
        button(session,Strings.t("net_ping_settings"),()->showPingSettings());
        label(session,Strings.t("mp_members"),14,SettingsMenu.GOLD,true);
        roster=vertical(session);
        client.attach(this::render);
    }

    void close() {
        if (dialog != null) dialog.dismiss();
        roomPassword.setText("");
        client.detach();
    }

    void showProfiles(SaveReader.Result result, int observedSlot) {
        reading = false;
        selected = null;
        if (result.status == SaveReader.Status.OK)
            for (SaveReader.Profile profile : result.profiles)
                if (profile.slot == observedSlot && client.canUse(profile)) selected = profile;
        switch (result.status) {
            case OK: profileMessage = "mp_active_unknown"; break;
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

    private TextView presenceCounter(LinearLayout parent, String title, int color) {
        LinearLayout column = vertical(parent);
        column.setLayoutParams(new LinearLayout.LayoutParams(0, -2, 1));
        TextView value = label(column, "—", 22, color, true);
        value.setGravity(android.view.Gravity.CENTER);
        TextView caption = label(column, Strings.t(title), 12, SettingsMenu.DIM, false);
        caption.setGravity(android.view.Gravity.CENTER);
        return value;
    }

    private static void showCount(TextView view, boolean available, int count) {
        String text = available ? Integer.toString(count) : "—";
        if (!text.contentEquals(view.getText())) view.setText(text);
    }

    private void render() {
        boolean presenceAvailable = client.status == MultiplayerClient.Status.ONLINE && client.onlinePlayers >= 0;
        showCount(onlineCount, presenceAvailable, client.onlinePlayers);
        showCount(normalCount, presenceAvailable, client.normalPlayers);
        showCount(invaderCount, presenceAvailable, client.invaderPlayers);
        status.setText(client.lanMode()?Strings.t("lan_mode")+" · "+Strings.t("mp_status_" + client.status.name().toLowerCase(Locale.ROOT)):Strings.t("mp_status_" + client.status.name().toLowerCase(Locale.ROOT)));
        lanModeButton.setText(client.lanMode()?Strings.t("lan_switch_global"):Strings.t("lan_switch_local"));
        enabled(lanModeButton,!client.lanBusy()&&client.room==null);
        lanDirect.setVisibility(client.lanMode()?View.VISIBLE:View.GONE);
        lanDiscoveryNote.setVisibility(client.lanMode()?View.VISIBLE:View.GONE);
        enabled(serversButton,!client.lanMode()&&client.status==MultiplayerClient.Status.ONLINE);
        String best=client.bestRelayServer();
        bestServer.setText(client.lanMode()?Strings.t("net_servers_lan"):best.isEmpty()?Strings.t("net_servers_unknown"):Strings.t("net_servers_best")+": "+best);
        serverList.setText(client.relayServers());
        lanNote.setVisibility(client.lanMode()?View.VISIBLE:View.GONE);
        if(!countryManual){countryCode=client.suggestedCountry();paintCountry();}
        String notice=client.error!=null?"mp_error_"+client.error:client.invasionResultKey;
        error.setVisibility(notice==null?View.GONE:View.VISIBLE);
        if(notice!=null){
            error.setText(Strings.t(notice));
            error.setTextColor(client.error!=null||notice.endsWith("_loss")?0xFFF0998E:
                notice.endsWith("_win")?0xFFB3CC87:SettingsMenu.GOLD);
        }
        boolean inRoom = client.room != null;
        historyPanel.setVisibility(inRoom ? View.GONE : View.VISIBLE);
        serverMural.setVisibility(inRoom ? View.GONE : View.VISIBLE);
        if (!inRoom) renderHistory();
        lobby.setVisibility(inRoom ? View.GONE : View.VISIBLE);
        createPanel.setVisibility(!inRoom && creating ? View.VISIBLE : View.GONE);
        status.setTextColor(client.status == MultiplayerClient.Status.ONLINE ? 0xFFB3CC87 : SettingsMenu.GOLD);
        session.setVisibility(inRoom ? View.VISIBLE : View.GONE);
        openChat.setVisibility(client.communication.available() ? View.VISIBLE : View.GONE);
        character.setText(reading ? Strings.t("profile_loading")
                : selected == null ? Strings.t(profileMessage) : characterLabel(selected));
        selection.setVisibility(inRoom ? View.GONE : View.VISIBLE);
        enabled(refresh, !reading && !inRoom);
        create.setVisibility(inRoom || creating ? View.GONE : View.VISIBLE);

        if (inRoom) {
            if (creating) clearForm();
            if (dialog != null) dialog.dismiss();
            sessionTitle.setText(client.room.name);
            leave.setText(Strings.t(isHost() ? "mp_close_room" : "mp_leave"));
            MultiplayerHistory.Entry current = client.history.current();
            String details = summary(client.room);
            if(client.lanMode()&&isHost())details+="\n"+Strings.t("lan_host_ip")+": "+client.lanAddresses();
            if(showRoomPing()) details += "\n"+Strings.t("net_room_ping")+": "+(client.roomPing()<0?"—":client.roomPing()+" ms");
            if (current != null)
                details += "\n" + Strings.t("mp_history_time", duration(client.history.elapsed(current)));
            sessionDetails.setText(details);
            renderMembers();
            return;
        }

        if (!memberRows.isEmpty()) {
            roster.removeAllViews();
            memberRows.clear();
        }
        boolean ready = client.ready() && !reading && selected != null;
        enabled(create, ready);
        enabled(createConfirm, ready);
        if (creating) formError.setVisibility(formError.length() == 0 ? View.GONE : View.VISIBLE);
        paintInvasion();
        roomCount.setText(client.status == MultiplayerClient.Status.ONLINE ? Strings.t("mp_room_count",client.rooms.size()) : "");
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

    private String duration(long ms) {
        long minutes=ms/60000;
        return String.format(Locale.ROOT,"%02d:%02d:%02d",minutes/60,minutes%60,(ms/1000)%60);
    }

    private void renderHistory() {
        java.util.List<MultiplayerHistory.Entry> entries=client.history.list();
        boolean ready=client.ready() && selected!=null && !reading;
        StringBuilder sig=new StringBuilder().append(ready);
        for(MultiplayerHistory.Entry e:entries) sig.append('|').append(e.key).append(':').append(e.last).append(':').append(e.duration).append(':').append(e.visits);
        for(MultiplayerClient.Room r:client.rooms) sig.append('|').append(r.id).append(':').append(r.count);
        if(sig.toString().equals(historySignature)) return;
        historySignature=sig.toString();
        historyRows.removeAllViews();
        if(entries.isEmpty()) label(historyRows,Strings.t("mp_history_empty"),13,SettingsMenu.DIM,false);
        for(MultiplayerHistory.Entry e:entries) {
            LinearLayout row=card(historyRows);
            label(row,e.name+"  ·  "+Strings.t("mp_role_"+e.role),15,SettingsMenu.TEXT,true);
            label(row,Strings.t("mp_history_time",duration(e.duration))+"  ·  "+Strings.t("mp_history_visits",e.visits),13,SettingsMenu.DIM,false);
            label(row,e.limit+"  ·  "+Strings.t("mp_difficulty_"+e.difficulty)+"  ·  "+Strings.t(e.invasions?"mp_allow_invasions":"mp_invasions_off"),12,SettingsMenu.DIM,false);
            if("host".equals(e.role)) {
                TextView action=button(row,Strings.t("mp_history_reopen"),()->{
                    if(!client.ready()||selected==null||client.room!=null)return;
                    clearForm(); creating=true; restoreKey=e.key;
                    if(!client.lanMode())client.lookupCountry();
                    roomName.setText(e.name); limit.set(e.limit-2);
                    for(int i=0;i<DIFFICULTIES.length;i++)if(DIFFICULTIES[i].equals(e.difficulty))difficulty.set(i);
                    allowInvasion=e.invasions; paintInvasion(); render(); roomPassword.requestFocus();
                });
                enabled(action,ready);
            } else {
                MultiplayerClient.Room live=null;
                for(MultiplayerClient.Room r:client.rooms)if(r.id.equals(e.roomId))live=r;
                final MultiplayerClient.Room target=live;
                TextView action=button(row,Strings.t(target==null?"mp_history_unavailable":"mp_join"),()->{if(target!=null)joinDialog(target);});
                enabled(action,ready && target!=null && target.count<target.limit);
            }
        }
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
        String result=Strings.t("mp_summary", room.count, room.limit, Strings.t("mp_difficulty_" + room.difficulty), Strings.t(invasions));
        if(room.country.matches("[A-Z]{2}")) result+=" · "+flag(room.country)+" "+new Locale("",room.country).getDisplayCountry();
        if("lan".equals(room.transport))result+=" · LAN";
        else {result+="\n"+Strings.t("net_room_server")+": "+room.server;if(!room.relayRegions.isEmpty())result+="\n"+Strings.t("net_room_relays")+": "+room.relayRegions;}
        if(showRoomPing() && client.room==null && room.ping>=0) result+=" · "+room.ping+" ms";
        return result;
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
            show(new EnhancedDialog.Builder(activity).setTitle(Strings.t("mp_confirm_invade"))
                    .setMessage(target.name + "\n\n" + Strings.t("mp_share_identity"))
                    .setPositiveButton(Strings.t("mp_invade"), (d, which) -> { if (selected != null && client.ready() && client.room == null) client.join(selected, target, null); })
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
        final LinearLayout view = card(roster);
        final LinearLayout row = horizontal(view);
        final LinearLayout identity = vertical(row);
        final TextView name = label(identity, "", 15, SettingsMenu.TEXT, true);
        final TextView detail = label(identity, "", 12, SettingsMenu.DIM, false);
        final TextView retry = button(row, Strings.t("mp_retry"), () -> client.retry(member));

        MemberRow() {
            identity.setLayoutParams(new LinearLayout.LayoutParams(0, -2, 1));
            name.setPadding(menu.dp(5), menu.dp(3), menu.dp(5), 0);
            detail.setPadding(menu.dp(5), menu.dp(2), menu.dp(5), menu.dp(3));
        }

        void update(MultiplayerClient.Member member) {
            this.member = member;
            MultiplayerPeers.State link = client.linkState(member);
            String state = !member.online ? "mp_peer_interrupted" : member.id.equals(client.self) ? "mp_you"
                    : link == null ? "mp_peer_in_room" : "mp_peer_" + link.name().toLowerCase(Locale.ROOT);
            name.setText(member.name + "  ·  " + Strings.t("profile_level", member.level));
            String extra=showPlayerPing()?client.peerNetwork(member):"";
            detail.setText(Strings.t("mp_role_" + member.role) + "  ·  " + Strings.t(state)+(extra.isEmpty()?"":" · "+extra));
            retry.setVisibility(link == MultiplayerPeers.State.FAILED ? View.VISIBLE : View.GONE);
            enabled(retry, client.ready() && member.online);
        }
    }

    private static String flag(String code){return new String(Character.toChars(0x1F1E6+code.charAt(0)-'A'))+new String(Character.toChars(0x1F1E6+code.charAt(1)-'A'));}
    private android.content.SharedPreferences networkPrefs(){return activity.getSharedPreferences("network_ui",0);}
    private boolean showRoomPing(){return networkPrefs().getBoolean("room_ping",true);}
    private boolean showPlayerPing(){return networkPrefs().getBoolean("player_ping",true);}
    private void showPingSettings(){
        LinearLayout form=form();
        TextView roomToggle=button(form,(showRoomPing()?"✓ ":"□ ")+Strings.t("net_room_ping"),()->{});
        roomToggle.setOnClickListener(v->{networkPrefs().edit().putBoolean("room_ping",!showRoomPing()).apply();roomToggle.setText((showRoomPing()?"✓ ":"□ ")+Strings.t("net_room_ping"));render();});
        TextView playerToggle=button(form,(showPlayerPing()?"✓ ":"□ ")+Strings.t("net_player_ping"),()->{});
        playerToggle.setOnClickListener(v->{networkPrefs().edit().putBoolean("player_ping",!showPlayerPing()).apply();playerToggle.setText((showPlayerPing()?"✓ ":"□ ")+Strings.t("net_player_ping"));render();});
        GameActivity.showImmersive(new EnhancedDialog.Builder(activity).setTitle(Strings.t("net_quality")).setView(form).setPositiveButton(Strings.t("ok"),null).create());
    }

    private void openCreate() {
        if (!creating && client.ready() && selected != null) {
            creating=true;
            if(!client.lanMode())client.lookupCountry();
            formError.setText("");
            render();
            roomName.requestFocus();
        }
    }

    private void paintInvasion() {
        invasions.setText((allowInvasion ? "✓  " : "□  ") + Strings.t("mp_allow_invasions"));
        invasions.setSelected(allowInvasion);
        enabled(invasions,!client.lanMode());
    }

    private void clearForm() {
        creating=false;
        restoreKey=null;
        roomName.setText("");
        roomPassword.setText("");
        limit.set(2);
        difficulty.set(0);
        countryManual=false;countryCode=client.suggestedCountry();paintCountry();
        allowInvasion=false;
        paintInvasion();
        formError.setText("");
        formError.setVisibility(View.GONE);
        createPanel.setVisibility(View.GONE);
    }

    private void submitCreate() {
        if (!client.ready() || selected==null || client.room!=null) return;
        String name=roomName.getText().toString().trim(), pass=roomPassword.getText().toString();
        if(name.isEmpty() || pass.length()<4 || pass.trim().isEmpty()) {
            formError.setText(Strings.t("mp_error_invalid_fields"));
            formError.setVisibility(View.VISIBLE);
            return;
        }
        formError.setText("");
        client.create(selected,name,pass,2+limit.index,DIFFICULTIES[difficulty.index],!client.lanMode()&&allowInvasion,restoreKey,countryCode,client.lanMode()?"lan":"auto");
        roomPassword.setText("");
    }

    private void paintCountry(){
        String label=countryCode.isEmpty()?Strings.t("net_country_hidden"):flag(countryCode)+"  "+new Locale("",countryCode).getDisplayCountry();
        if(!countryManual)label+=" · "+Strings.t(client.countryDetected()?"net_country_ip":"net_country_auto");
        country.setText(label);
    }
    private static String fold(String value){
        return java.text.Normalizer.normalize(value,java.text.Normalizer.Form.NFD).replaceAll("\\p{M}","").toLowerCase(Locale.ROOT);
    }
    private void showCountryPicker(){
        LinearLayout form=form();
        EditText search=field(form,"net_country_search",80,false);
        LinearLayout results=vertical(form);
        EnhancedDialog sheet=inputDialog("net_country",form,"ok");
        sheet.getButton(EnhancedDialog.BUTTON_POSITIVE).setOnClickListener(v->sheet.dismiss());
        java.util.List<String> codes=new java.util.ArrayList<>(java.util.Arrays.asList(Locale.getISOCountries()));
        codes.sort((a,b)->java.text.Collator.getInstance().compare(new Locale("",a).getDisplayCountry(),new Locale("",b).getDisplayCountry()));
        Runnable filter=()->{
            results.removeAllViews();String query=fold(search.getText().toString().trim());
            button(results,Strings.t("net_country_auto"),()->{countryManual=false;countryCode=client.suggestedCountry();paintCountry();sheet.dismiss();client.lookupCountry();});
            button(results,Strings.t("net_country_hidden"),()->{countryManual=true;countryCode="";paintCountry();sheet.dismiss();});
            for(String code:codes){
                Locale loc=new Locale("",code);String title=loc.getDisplayCountry();
                if(!query.isEmpty()&&!fold(title+" "+loc.getDisplayCountry(Locale.ENGLISH)+" "+code).contains(query))continue;
                button(results,flag(code)+"  "+title,()->{countryManual=true;countryCode=code;paintCountry();sheet.dismiss();});
            }
        };
        search.addTextChangedListener(new android.text.TextWatcher(){
            public void beforeTextChanged(CharSequence s,int start,int count,int after){}
            public void onTextChanged(CharSequence s,int start,int before,int count){filter.run();}
            public void afterTextChanged(android.text.Editable s){}
        });filter.run();
    }
    private void showLanAddress(){
        LinearLayout form=form();
        label(form,Strings.t("lan_direct_hint"),13,SettingsMenu.DIM,false);
        EditText ip=field(form,"lan_ip_hint",80,false);
        EnhancedDialog sheet=inputDialog("lan_direct_ip",form,"ok");
        sheet.getButton(EnhancedDialog.BUTTON_POSITIVE).setOnClickListener(v->{client.lanSearch(ip.getText().toString().trim());sheet.dismiss();});
    }
    private void joinDialog(MultiplayerClient.Room room) {
        if (!client.ready() || selected == null) return;
        LinearLayout form = form();
        label(form, room.name, 16, SettingsMenu.GOLD, true);
        EditText password = field(form, "mp_password", 64, true);
        label(form, Strings.t("mp_share_identity"), 13, SettingsMenu.DIM, false);
        EnhancedDialog sheet = inputDialog("mp_join", form, "mp_join");
        sheet.getButton(EnhancedDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            if (!client.ready() || selected == null) return;
            String pass = password.getText().toString();
            if (!verifyPassword(password, pass)) return;
            client.join(selected, room, pass);
            sheet.dismiss();
        });
    }

    private boolean verifyPassword(EditText field, String password) {
        if (password.length() >= 4 && !password.trim().isEmpty()) return true;
        field.setHint(Strings.t("mp_password_hint"));
        field.setText("");
        field.requestFocus();
        return false;
    }

    private void show(EnhancedDialog next) {
        dialog = next;
        next.setOnDismissListener(d -> { if (dialog == next) dialog = null; });
        GameActivity.showImmersive(next);
    }

    private EnhancedDialog inputDialog(String title, LinearLayout form, String action) {
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(form);
        EnhancedDialog sheet = new EnhancedDialog.Builder(activity).setTitle(Strings.t(title)).setView(scroll)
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
        edit.setTextSize(14);
        edit.setImeOptions(EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);
        edit.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        EnhancedDialog.styleField(edit);
        form.addView(edit, new LinearLayout.LayoutParams(-1, -2));
        return edit;
    }

    private final class Selector {
        final String[] values;
        final TextView value;
        int index;
        Selector(LinearLayout parent,String[] values,int initial) {
            this.values=values;
            LinearLayout row=horizontal(parent);
            TextView prev=button(row,"‹",()->set(index-1));
            value=label(row,"",14,SettingsMenu.TEXT,true);
            value.setGravity(android.view.Gravity.CENTER);
            value.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
            TextView next=button(row,"›",()->set(index+1));
            for(TextView arrow:new TextView[]{prev,next}) {
                arrow.setPadding(menu.dp(7),menu.dp(5),menu.dp(7),menu.dp(5));
                arrow.setMinWidth(menu.dp(32));
            }
            prev.setContentDescription("−");
            next.setContentDescription("+");
            set(initial);
        }
        void set(int n){index=(n+values.length)%values.length;value.setText(values[index]);}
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
        button.setMinHeight(menu.dp(40));
        actionIcon(button,text);
        button.setOnClickListener(v -> action.run());
        parent.addView(button);
        return button;
    }

    private TextView primary(LinearLayout parent,String text,Runnable action) {
        TextView v=EnhancedDialog.action(activity,text,true);
        actionIcon(v,text);
        v.setOnClickListener(w->action.run());
        parent.addView(v);
        return v;
    }

    private static void actionIcon(TextView v,String text){
        String[] keys={"comm_settings","profile_refresh","net_servers_refresh","mp_create","lan_direct_ip","cancel","comm_chat","mp_leave","net_ping_settings","mp_join","mp_invade","mp_retry","mp_history_reopen"};
        String[] icons={"settings","refresh","refresh","plus","wifi","close","chat","exit","pulse","join","shield","refresh","refresh"};
        for(int i=0;i<keys.length;i++)if(text.equals(Strings.t(keys[i]))){MenuIcons.apply(v,icons[i]);return;}
    }
    private static void enabled(TextView button, boolean enabled) {
        button.setEnabled(enabled);
        button.setFocusable(enabled);
        button.setAlpha(enabled ? 1f : 0.55f);
    }
}
