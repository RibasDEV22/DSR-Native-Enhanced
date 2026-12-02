package com.dsrnative.app;

import android.Manifest;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import org.webrtc.PeerConnection;

import java.util.ArrayDeque;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.function.Consumer;

/** Room-scoped text and voice. The server assigns fresh, channel-scoped links. */
final class MultiplayerCommunication implements MultiplayerPeers.Events {
    static final int MAX_TEXT = 400;
    static final int COOP_ON_INVASION = 1, INVADERS_ONLY = 2;
    private static final int VERSION = 1, MAX_MESSAGES = 50;

    static final class Message {
        final String author, text;
        Message(String author, String text) { this.author = author; this.text = text; }
    }

    private static final class Link {
        final String generation;
        MultiplayerPeers.State state = MultiplayerPeers.State.CONNECTING;
        int retries;
        Link(String generation) { this.generation = generation; }
    }

    private final Context context;
    private final MultiplayerClient lobby;
    private final SharedPreferences settings;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Map<String, Link> links = new LinkedHashMap<>();
    private final Map<String, ArrayDeque<Message>> transcripts = new HashMap<>();
    private MultiplayerPeers transport;
    private Runnable listener;
    private Consumer<Message> incomingListener;
    private boolean supported, voice;
    private String roomId, channel, notice;
    private int options, advertisedOptions, pendingOptions, request;
    private long nextSend;

    MultiplayerCommunication(Context context, MultiplayerClient lobby) {
        this.context = context;
        this.lobby = lobby;
        settings = context.getSharedPreferences("multiplayer_communication", Context.MODE_PRIVATE);
        options = settings.getInt("channel_options", 0);
    }

    void setListener(Runnable listener, Consumer<Message> incomingListener) {
        this.listener = listener;
        this.incomingListener = incomingListener;
    }

    boolean option(int option) { return (options & option) != 0; }
    void toggleOption(int option) {
        options ^= option;
        settings.edit().putInt("channel_options", options).apply();
        syncOptions();
        publish();
    }

    JSONObject hello() {
        request = 0;
        advertisedOptions = options;
        return preferences(options);
    }

    void welcome(JSONObject value) {
        supported = value.optInt("communication") == VERSION;
        publish();
    }

    private static JSONObject preferences(int options) {
        return MultiplayerClient.json("v", VERSION, "coopOnInvasion", (options & COOP_ON_INVASION) != 0,
                "invadersOnly", (options & INVADERS_ONLY) != 0);
    }

    void syncOptions() {
        if (supported && lobby.readyForCommand() && request == 0 && options != advertisedOptions) {
            pendingOptions = options;
            request = lobby.send("comm_preferences", MultiplayerClient.json("preferences", preferences(pendingOptions)));
        }
        applyVoice();
    }

    void acknowledge(int id, boolean accepted) {
        if (request == 0 || request != id) return;
        request = 0;
        if (accepted) {
            advertisedOptions = pendingOptions;
            syncOptions();
        } else {
            options = advertisedOptions;
            settings.edit().putInt("channel_options", options).apply();
            notice = "comm_unavailable";
            applyVoice();
        }
        publish();
    }

    void updateSession(String roomId, JSONObject route, List<PeerConnection.IceServer> ice) throws JSONException {
        if (route == null) { resetRoom(); return; }
        String nextChannel = route.getString("channel");
        if (!"world".equals(nextChannel) && !"coop".equals(nextChannel) && !"invaders".equals(nextChannel))
            throw new JSONException("invalid communication channel");
        if (!roomId.equals(this.roomId)) resetRoom();
        this.roomId = roomId;
        if (!nextChannel.equals(channel)) {
            // Revoke the old route before enabling any links in the next channel.
            if (transport != null) transport.setVoice(false);
            notice = null;
            channel = nextChannel;
        }

        Map<String, JSONObject> expected = new LinkedHashMap<>();
        JSONArray array = route.getJSONArray("links");
        for (int i = 0; i < array.length(); i++) {
            JSONObject pair = array.getJSONObject(i);
            expected.put(pair.getString("id"), pair);
        }
        links.keySet().removeIf(id -> {
            if (expected.containsKey(id)) return false;
            transport.close(id);
            return true;
        });
        for (Map.Entry<String, JSONObject> entry : expected.entrySet()) {
            String id = entry.getKey();
            JSONObject pair = entry.getValue();
            String generation = pair.getString("link");
            Link old = links.get(id);
            if (old != null && old.generation.equals(generation)) continue;
            Link link = new Link(generation);
            if (old != null) link.retries = old.retries;
            links.put(id, link);
            if (transport == null) transport = new MultiplayerPeers(context, this, true);
            transport.open(id, generation, pair.getBoolean("offerer"), ice,pair.optBoolean("trickleIce"),lobby.room==null?"auto":lobby.room.transport);
        }
        if (links.isEmpty()) closeTransport();
        applyVoice();
        publish();
    }

    void disconnected() {
        request = 0;
        closeTransport();
        publish();
    }

    void resetRoom() {
        closeTransport();
        roomId = null;
        channel = null;
        voice = false;
        notice = null;
        nextSend = 0;
        transcripts.clear();
        publish();
    }

    void shutdown() {
        setListener(null, null);
        resetRoom();
        main.removeCallbacksAndMessages(null);
    }

    boolean available() { return supported && roomId != null && lobby.room != null; }
    boolean ready() { return available() && lobby.readyForCommand() && request == 0 && options == advertisedOptions; }
    String roomId() { return roomId; }
    String channel() { return channel; }
    String notice() { return notice; }
    boolean voiceOn() { return voice; }
    int contacts() { return links.size(); }
    boolean connecting() {
        for (Link link : links.values()) {
            if (link.state != MultiplayerPeers.State.FAILED || link.retries <= 2) return true;
        }
        return false;
    }
    int connected() {
        int count = 0;
        for (Link link : links.values()) if (link.state == MultiplayerPeers.State.CONNECTED) count++;
        return count;
    }

    Iterable<Message> messages() {
        ArrayDeque<Message> messages = transcripts.get(channel);
        return messages == null ? Collections.emptyList() : messages;
    }

    void setVoice(boolean enabled) {
        if (enabled && (!ready() || !hasRecordPermission())) return;
        voice = enabled;
        notice = null;
        applyVoice();
        publish();
    }

    private boolean hasRecordPermission() {
        return context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    private void applyVoice() {
        if (transport != null) transport.setVoice(voice && ready() && hasRecordPermission());
    }

    void sendText(String input, Consumer<Boolean> result) {
        if (!ready() || transport == null || SystemClock.elapsedRealtime() < nextSend) {
            result.accept(false);
            return;
        }
        String text = input.trim();
        if (!validText(text)) { result.accept(false); return; }
        Map<String, String> recipients = new HashMap<>();
        for (Map.Entry<String, Link> entry : links.entrySet()) {
            if (entry.getValue().state == MultiplayerPeers.State.CONNECTED)
                recipients.put(entry.getKey(), entry.getValue().generation);
        }
        if (recipients.isEmpty()) { result.accept(false); return; }
        nextSend = SystemClock.elapsedRealtime() + 500;
        String sentRoom = roomId, sentChannel = channel;
        transport.sendText(recipients, text, count -> main.post(() -> {
            if (count > 0 && sentRoom.equals(roomId)) {
                addMessage(sentChannel, Strings.t("comm_you"), text);
                result.accept(true);
            } else result.accept(false);
        }));
    }

    static boolean validText(String value) {
        if (value.length() > MAX_TEXT || value.trim().isEmpty()) return false;
        for (int i = 0; i < value.length();) {
            int code = value.codePointAt(i);
            int type = Character.getType(code);
            if (type == Character.CONTROL || type == Character.SURROGATE
                    || (type == Character.FORMAT && code != 0x200D)) return false;
            i += Character.charCount(code);
        }
        return true;
    }

    private Message addMessage(String channel, String author, String text) {
        ArrayDeque<Message> messages = transcripts.computeIfAbsent(channel, key -> new ArrayDeque<>());
        if (messages.size() >= MAX_MESSAGES) messages.removeFirst();
        Message message = new Message(author, text);
        messages.addLast(message);
        publish();
        return message;
    }

    private void closeTransport() {
        links.clear();
        if (transport != null) transport.shutdown();
        transport = null;
    }

    private Link matching(String id, String generation) {
        Link link = links.get(id);
        return link != null && link.generation.equals(generation) ? link : null;
    }

    void receiveSignal(JSONObject value) throws JSONException {
        String from = value.getString("from");
        String generation = value.getString("link");
        if (matching(from, generation) != null)
            transport.signal(from, generation, value.getString("kind"), value.getString("sdp"));
    }

    @Override public void signal(String id, String link, String kind, String sdp) {
        main.post(() -> {
            if (matching(id, link) != null && lobby.readyForCommand())
                lobby.send("comm_signal", MultiplayerClient.json("to", id, "link", link, "kind", kind, "sdp", sdp));
        });
    }

    @Override public void state(String id, String generation, MultiplayerPeers.State state) {
        main.post(() -> {
            Link link = matching(id, generation);
            if (link == null) return;
            link.state = state;
            if (state == MultiplayerPeers.State.CONNECTED) link.retries = 0;
            if (state == MultiplayerPeers.State.FAILED && link.retries++ < 2) main.postDelayed(() -> {
                if (matching(id, generation) != null && lobby.readyForCommand())
                    lobby.send("comm_retry", MultiplayerClient.json("to", id, "link", generation));
            }, 5500);
            publish();
        });
    }

    @Override public void message(String id, String generation, String text) {
        main.post(() -> {
            if (!ready() || matching(id, generation) == null) return;
            for (MultiplayerClient.Member member : lobby.members) {
                if (!member.id.equals(id)) continue;
                Message message = addMessage(channel, member.name, text);
                if (incomingListener != null) incomingListener.accept(message);
                break;
            }
        });
    }

    @Override public void voiceError(MultiplayerPeers source) {
        main.post(() -> {
            if (transport == source && voice) {
                voice = false;
                notice = "comm_voice_error";
                applyVoice();
                publish();
            }
        });
    }

    private void publish() { if (listener != null) listener.run(); }
}
