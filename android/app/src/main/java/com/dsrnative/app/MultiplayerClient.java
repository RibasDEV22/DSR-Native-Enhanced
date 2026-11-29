package com.dsrnative.app;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import org.webrtc.PeerConnection;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ThreadLocalRandom;
import java.util.concurrent.TimeUnit;

import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.Response;
import okhttp3.WebSocket;
import okhttp3.WebSocketListener;

/** Activity-scoped lobby client. Socket and peer events enter its state machine on the main looper. */
final class MultiplayerClient implements MultiplayerPeers.Events {
    enum Status { OFFLINE, CONNECTING, ONLINE, RECONNECTING, INCOMPATIBLE }

    static final class Room {
        final String id, name, difficulty;
        final int count, limit;
        final boolean allowInvasion, invasionOpen;

        Room(JSONObject value) throws JSONException {
            id = value.getString("id");
            name = value.getString("name");
            difficulty = value.getString("difficulty");
            count = value.getInt("count");
            limit = value.getInt("limit");
            allowInvasion = value.getBoolean("allowInvasion");
            invasionOpen = value.getBoolean("invasionOpen");
        }
    }

    static final class Member {
        final String id, role, name, link;
        final int level;
        final boolean online;

        Member(JSONObject value) throws JSONException {
            id = value.getString("id");
            role = value.getString("role");
            link = value.optString("link");
            online = value.getBoolean("online");
            JSONObject character = value.getJSONObject("character");
            name = character.getString("name");
            level = character.getInt("level");
        }
    }

    private static final class Link {
        final String generation;
        MultiplayerPeers.State state = MultiplayerPeers.State.CONNECTING;
        Link(String generation) { this.generation = generation; }
    }

    private static final int VERSION = 1;
    private final Context context;
    final MultiplayerHistory history;
    final MultiplayerCommunication communication;
    private String restoreKey;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final OkHttpClient http = new OkHttpClient.Builder()
            .connectTimeout(12, TimeUnit.SECONDS).pingInterval(20, TimeUnit.SECONDS)
            .retryOnConnectionFailure(false).build();
    private final Map<String, Link> links = new HashMap<>();
    private final Map<String, Integer> retries = new HashMap<>();
    private final Runnable reconnect = this::connect;
    private final Runnable handshakeTimeout = () -> disconnected(this.socket);
    private final Runnable requestTimeout = () -> disconnected(this.socket);
    private final Runnable heartbeat = this::keepalive;

    private Runnable listener;
    private WebSocket socket;
    private MultiplayerPeers peers;
    private String resume, lastDirectory = "";
    private int sequence, request, failures;
    private boolean foreground = true, roomSnapshot, wantLeave, closed;

    Status status = Status.OFFLINE;
    String error, self;
    Room room;
    List<Room> rooms = Collections.emptyList();
    List<Member> members = Collections.emptyList();

    MultiplayerClient(Context context) {
        this.context = context.getApplicationContext();
        history = new MultiplayerHistory(this.context);
        communication = new MultiplayerCommunication(this.context, this);
    }

    void attach(Runnable listener) {
        this.listener = listener;
        ensureConnection();
        notifyMenu();
    }

    void detach() {
        listener = null;
        closeWhenIdle();
    }

    void foreground(boolean visible) {
        foreground = visible;
        if (visible) ensureConnection();
        else closeWhenIdle();
    }

    void shutdown() {
        communication.shutdown();
        history.end();
        closed = true;
        listener = null;
        main.removeCallbacksAndMessages(null);
        WebSocket current = socket;
        if (current != null) {
            if (status == Status.ONLINE) {
                if (room != null || request != 0) send("leave", new JSONObject());
                current.close(1000, null);
            } else {
                current.cancel();
            }
            socket = null;
        }
        clearLinks();
        http.connectionPool().evictAll();
        http.dispatcher().executorService().shutdown();
    }

    boolean ready() { return status == Status.ONLINE && roomSnapshot && !wantLeave && request == 0; }

    boolean canUse(SaveReader.Profile profile) {
        return profile != null && profile.characterName != null && profile.level >= 1 && profile.level <= 999;
    }

    void create(SaveReader.Profile profile, String name, String password, int limit, String difficulty,
                boolean allowInvasion, String savedKey) {
        if (!canJoin(profile)) return;
        if (!validPassword(password) || !validText(name, 48)) { report("invalid_fields"); return; }
        restoreKey = savedKey;
        command("create", json("character", identity(profile), "name", name, "password", password,
                "limit", limit, "difficulty", difficulty, "allowInvasion", allowInvasion));
    }

    void join(SaveReader.Profile profile, Room target, String password) {
        if (!canJoin(profile)) return;
        if (password != null && !validPassword(password)) { report("password"); return; }
        restoreKey = null;
        JSONObject data = json("character", identity(profile), "room", target.id,
                "role", password == null ? "invader" : "ally");
        if (password != null) put(data, "password", password);
        command("join", data);
    }

    void leave() {
        if (room == null || wantLeave) return;
        history.end();
        restoreKey = null;
        wantLeave = true;
        error = null;
        room = null;
        members = Collections.emptyList();
        communication.resetRoom();
        clearLinks();
        if (readyForCommand() && request == 0) command("leave", new JSONObject());
        notifyMenu();
    }

    MultiplayerPeers.State linkState(Member member) {
        Link link = links.get(member.id);
        return link == null ? null : link.state;
    }

    void retry(Member member) {
        if (!ready() || linkState(member) != MultiplayerPeers.State.FAILED) return;
        retries.put(member.id, 0);
        sendRetry(member.id, member.link);
    }

    private boolean canJoin(SaveReader.Profile profile) {
        return ready() && room == null && canUse(profile);
    }

    private static JSONObject identity(SaveReader.Profile profile) {
        return json("name", profile.characterName, "level", profile.level);
    }

    private static boolean validPassword(String value) { return value.length() >= 4 && validText(value, 64); }

    private static boolean validText(String value, int max) {
        if (value.length() > max || value.trim().isEmpty()) return false;
        for (int i = 0; i < value.length();) {
            int code = value.codePointAt(i);
            int type = Character.getType(code);
            if (type == Character.CONTROL || type == Character.FORMAT || type == Character.SURROGATE) return false;
            i += Character.charCount(code);
        }
        return true;
    }

    private void command(String type, JSONObject data) {
        error = null;
        request = send(type, data);
        if (request != 0) main.postDelayed(requestTimeout, 12000);
        notifyMenu();
    }

    private boolean active() {
        return !closed && ((foreground && listener != null) || room != null || request != 0 || wantLeave);
    }

    private void ensureConnection() {
        if (socket == null && active() && status != Status.INCOMPATIBLE && !main.hasCallbacks(reconnect)) connect();
    }

    private void connect() {
        if (!active() || socket != null) return;
        status = failures == 0 ? Status.CONNECTING : Status.RECONNECTING;
        Request endpoint = new Request.Builder().url(BuildConfig.MULTIPLAYER_URL).build();
        socket = http.newWebSocket(endpoint, new WebSocketListener() {
            @Override public void onOpen(WebSocket ws, Response response) {
                main.post(() -> {
                    if (socket != ws) { ws.cancel(); return; }
                    JSONObject hello = json("type", "hello", "v", VERSION, "communication", communication.hello());
                    if (resume != null) put(hello, "resume", resume);
                    if (!ws.send(hello.toString())) disconnected(ws);
                });
            }
            @Override public void onMessage(WebSocket ws, String value) {
                main.post(() -> receive(ws, value));
            }
            @Override public void onClosing(WebSocket ws, int code, String reason) {
                ws.close(1000, null);
                main.post(() -> disconnected(ws));
            }
            @Override public void onFailure(WebSocket ws, Throwable failure, Response response) {
                main.post(() -> disconnected(ws));
            }
        });
        main.postDelayed(handshakeTimeout, 65000);
        notifyMenu();
    }

    private void disconnected(WebSocket ws) {
        if (socket != ws || ws == null) return;
        socket = null;
        ws.cancel();
        main.removeCallbacks(handshakeTimeout);
        main.removeCallbacks(requestTimeout);
        main.removeCallbacks(heartbeat);
        roomSnapshot = false;
        history.pause();
        if (status == Status.INCOMPATIBLE) return;
        if (!active()) { closeWhenIdle(); return; }
        status = Status.RECONNECTING;
        communication.disconnected();
        long delay = Math.min(10000L, 750L << Math.min(failures++, 4)) + ThreadLocalRandom.current().nextInt(500);
        main.postDelayed(reconnect, delay);
        notifyMenu();
    }

    private void closeWhenIdle() {
        if (active()) return;
        main.removeCallbacks(reconnect);
        main.removeCallbacks(handshakeTimeout);
        main.removeCallbacks(requestTimeout);
        main.removeCallbacks(heartbeat);
        if (socket != null) {
            if (status == Status.ONLINE) socket.close(1000, null);
            else socket.cancel();
            socket = null;
        }
        resume = null;
        failures = 0;
        roomSnapshot = false;
        lastDirectory = "";
        rooms = Collections.emptyList();
        error = null;
        if (status != Status.INCOMPATIBLE) status = Status.OFFLINE;
    }

    private void clearLinks() {
        links.clear();
        retries.clear();
        if (peers != null) {
            peers.shutdown();
            peers = null;
        }
    }

    private void keepalive() {
        history.checkpoint();
        notifyMenu();
        if (status == Status.ONLINE && send("keepalive", new JSONObject()) != 0)
            main.postDelayed(heartbeat, 30000);
    }

    boolean readyForCommand() {
        return status == Status.ONLINE && roomSnapshot && socket != null;
    }

    int send(String type, JSONObject message) {
        if (socket == null || status != Status.ONLINE) return 0;
        if (sequence == Integer.MAX_VALUE) sequence = 0;
        int id = ++sequence;
        put(message, "type", type);
        put(message, "req", id);
        if (!socket.send(message.toString())) {
            disconnected(socket);
            return 0;
        }
        return id;
    }

    private void receive(WebSocket ws, String text) {
        if (socket != ws) return;
        try {
            if (text.length() > 65536) throw new JSONException("oversized frame");
            JSONObject value = new JSONObject(text);
            String type = value.getString("type");
            if ("error".equals(type) && "version".equals(value.optString("code"))) {
                incompatible(ws);
                return;
            }
            if ("welcome".equals(type)) {
                if (value.getInt("v") != VERSION) { incompatible(ws); return; }
                if (status == Status.ONLINE) throw new JSONException("duplicate welcome");
                main.removeCallbacks(handshakeTimeout);
                status = Status.ONLINE;
                failures = 0;
                resume = value.getString("resume");
                self = value.getString("id");
                communication.welcome(value);
                if (!value.getBoolean("resumed") && (room != null || request != 0)) report("session_expired");
                request = 0;
                main.postDelayed(heartbeat, 30000);
                notifyMenu();
                return;
            }
            if (status != Status.ONLINE) return;
            switch (type) {
                case "rooms": updateRooms(text, value.getJSONArray("rooms")); break;
                case "session": updateSession(value); break;
                case "comm_signal": communication.receiveSignal(value); break;
                case "signal": {
                    String from = value.getString("from");
                    String link = value.getString("link");
                    if (peers != null && match(from, link))
                        peers.signal(from, link, value.getString("kind"), value.getString("sdp"));
                    break;
                }
                case "ok":
                case "error":
                    communication.acknowledge(value.optInt("req"), "ok".equals(type));
                    if (request != 0 && request == value.optInt("req")) {
                        request = 0;
                        main.removeCallbacks(requestTimeout);
                        if ("error".equals(type)) { restoreKey = null; report(value.optString("code", "invalid")); }
                        else error = null;
                        closeWhenIdle();
                        notifyMenu();
                    }
                    break;
                default: break;
            }
        } catch (JSONException | IllegalArgumentException invalid) {
            disconnected(ws);
        }
    }

    private void incompatible(WebSocket ws) {
        history.end();
        restoreKey = null;
        status = Status.INCOMPATIBLE;
        socket = null;
        ws.cancel();
        main.removeCallbacks(handshakeTimeout);
        main.removeCallbacks(requestTimeout);
        main.removeCallbacks(heartbeat);
        room = null;
        members = Collections.emptyList();
        rooms = Collections.emptyList();
        request = 0;
        wantLeave = false;
        communication.resetRoom();
        clearLinks();
        notifyMenu();
    }

    private void updateRooms(String raw, JSONArray values) throws JSONException {
        if (raw.equals(lastDirectory)) return;
        List<Room> fresh = new ArrayList<>();
        for (int i = 0; i < values.length(); i++) fresh.add(new Room(values.getJSONObject(i)));
        lastDirectory = raw;
        rooms = fresh;
        notifyMenu();
    }

    private void updateSession(JSONObject value) throws JSONException {
        roomSnapshot = true;
        if (value.isNull("room")) {
            history.end();
            restoreKey = null;
            if ("room_closed".equals(value.optString("reason")) && room != null) error = "room_closed";
            room = null;
            members = Collections.emptyList();
            wantLeave = false;
            communication.resetRoom();
            communication.syncOptions();
            clearLinks();
            closeWhenIdle();
            notifyMenu();
            return;
        }
        if (wantLeave) {
            if (request == 0) command("leave", new JSONObject());
            return;
        }
        room = new Room(value.getJSONObject("room"));
        JSONArray array = value.getJSONArray("members");
        List<Member> fresh = new ArrayList<>();
        for (int i = 0; i < array.length(); i++) fresh.add(new Member(array.getJSONObject(i)));
        members = fresh;
        for (Member member : members) if (member.id.equals(self)) {
            history.session(room, member.role, restoreKey);
            restoreKey = null;
            break;
        }
        List<PeerConnection.IceServer> ice = loadIce(value.getJSONArray("ice"));
        reconcile(ice);
        communication.updateSession(room.id, value.optJSONObject("communication"), ice);
        communication.syncOptions();
        notifyMenu();
    }

    private static List<PeerConnection.IceServer> loadIce(JSONArray config) throws JSONException {
        List<PeerConnection.IceServer> ice = new ArrayList<>();
        for (int i = 0; i < config.length(); i++) {
            JSONObject entry = config.getJSONObject(i);
            JSONArray urls = entry.getJSONArray("urls");
            List<String> list = new ArrayList<>();
            for (int j = 0; j < urls.length(); j++) list.add(urls.getString(j));
            ice.add(PeerConnection.IceServer.builder(list).setUsername(entry.optString("username"))
                    .setPassword(entry.optString("credential")).createIceServer());
        }
        return ice;
    }

    private void reconcile(List<PeerConnection.IceServer> ice) {
        boolean host = false;
        Map<String, String> active = new LinkedHashMap<>();
        for (Member member : members) {
            if (member.id.equals(self)) host = "host".equals(member.role);
            else if (member.online && !member.link.isEmpty()) active.put(member.id, member.link);
        }
        Iterator<String> ids = links.keySet().iterator();
        while (ids.hasNext()) {
            String id = ids.next();
            if (!active.containsKey(id)) {
                peers.close(id);
                ids.remove();
                retries.remove(id);
            }
        }
        for (Map.Entry<String, String> entry : active.entrySet()) {
            String id = entry.getKey(), generation = entry.getValue();
            if (match(id, generation)) continue;
            links.put(id, new Link(generation));
            if (peers == null) peers = new MultiplayerPeers(context, this);
            peers.open(id, generation, host, ice);
        }
    }

    private boolean match(String id, String generation) {
        Link link = links.get(id);
        return link != null && link.generation.equals(generation);
    }

    @Override public void signal(String id, String link, String kind, String sdp) {
        main.post(() -> {
            if (match(id, link) && readyForCommand())
                send("signal", json("to", id, "link", link, "kind", kind, "sdp", sdp));
        });
    }

    @Override public void state(String id, String link, MultiplayerPeers.State state) {
        main.post(() -> {
            if (!match(id, link)) return;
            links.get(id).state = state;
            if (state == MultiplayerPeers.State.CONNECTED) retries.remove(id);
            if (state == MultiplayerPeers.State.FAILED && retries.getOrDefault(id, 0) < 2) {
                retries.merge(id, 1, Integer::sum);
                main.postDelayed(() -> sendRetry(id, link), 5500);
            }
            notifyMenu();
        });
    }

    private void sendRetry(String id, String link) {
        if (match(id, link) && readyForCommand() && links.get(id).state == MultiplayerPeers.State.FAILED)
            send("retry", json("to", id, "link", link));
    }

    private void report(String code) { error = code; notifyMenu(); }
    private void notifyMenu() { if (listener != null) listener.run(); }

    static JSONObject json(Object... fields) {
        JSONObject result = new JSONObject();
        for (int i = 0; i < fields.length; i += 2) put(result, (String) fields[i], fields[i + 1]);
        return result;
    }

    private static void put(JSONObject target, String key, Object value) {
        try { target.put(key, value); } catch (JSONException error) { throw new IllegalArgumentException(error); }
    }
}
