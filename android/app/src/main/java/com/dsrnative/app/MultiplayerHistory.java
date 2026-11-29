package com.dsrnative.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.SystemClock;
import org.json.*;
import java.util.*;

/** Local room history. All calls run on the client main looper. No passwords stored. */
final class MultiplayerHistory {
    private final SharedPreferences prefs;
    private final LinkedHashMap<String, Entry> entries = new LinkedHashMap<>();
    private Entry active;
    private long started = -1;
    private String activeRoom;

    static final class Entry {
        String key, roomId, name, difficulty, role;
        int limit, visits;
        boolean invasions;
        long duration, last;
        Entry(JSONObject j) {
            key=j.optString("key"); roomId=j.optString("roomId"); name=j.optString("name");
            difficulty=j.optString("difficulty","normal"); role=j.optString("role");
            limit=Math.max(2,Math.min(6,j.optInt("limit",4))); visits=j.optInt("visits");
            invasions=j.optBoolean("invasions"); duration=Math.max(0,j.optLong("duration")); last=j.optLong("last");
        }
        JSONObject json() throws JSONException {
            return new JSONObject().put("key",key).put("roomId",roomId).put("name",name)
                .put("difficulty",difficulty).put("role",role).put("limit",limit)
                .put("visits",visits).put("invasions",invasions).put("duration",duration).put("last",last);
        }
    }
    MultiplayerHistory(Context c) {
        prefs=c.getSharedPreferences("multiplayer_history_v1",Context.MODE_PRIVATE);
        try {
            JSONArray a=new JSONArray(prefs.getString("entries","[]"));
            for(int i=0;i<a.length();i++) {
                Entry e=new Entry(a.getJSONObject(i));
                if(!e.key.isEmpty() && ("host".equals(e.role)||"ally".equals(e.role))) entries.put(e.key,e);
            }
        } catch(JSONException ignored) {}
    }
    List<Entry> list() {
        List<Entry> result=new ArrayList<>(entries.values());
        result.sort((a,b)->Long.compare(b.last,a.last));
        return result;
    }
    Entry find(String key) { return entries.get(key); }
    long elapsed(Entry e) {
        return e.duration+(e==active && started>=0 ? Math.max(0,SystemClock.elapsedRealtime()-started):0);
    }
    Entry current() { return active; }
    void session(MultiplayerClient.Room room,String role,String restoreKey) {
        if(!"host".equals(role)&&!"ally".equals(role)) { end(); return; }
        if(active!=null && room.id.equals(activeRoom) && role.equals(active.role)) {
            if(started<0) started=SystemClock.elapsedRealtime();
            return;
        }
        end();
        Entry e="host".equals(role) && restoreKey!=null ? entries.get(restoreKey):null;
        if(e!=null && !"host".equals(e.role)) e=null;
        if(e==null) for(Entry candidate:entries.values())
            if(room.id.equals(candidate.roomId)&&role.equals(candidate.role)) { e=candidate; break; }
        if(e==null) {
            e=new Entry(new JSONObject()); e.key=UUID.randomUUID().toString(); entries.put(e.key,e);
        }
        e.roomId=room.id; e.name=room.name; e.role=role; e.difficulty=room.difficulty;
        e.limit=room.limit; e.invasions=room.allowInvasion; e.visits++; e.last=System.currentTimeMillis();
        active=e; activeRoom=room.id; started=SystemClock.elapsedRealtime();
        while(entries.size()>100) {
            List<Entry> sorted=list(); Entry oldest=sorted.get(sorted.size()-1);
            if(oldest==active) break; entries.remove(oldest.key);
        }
        persist();
    }
    void checkpoint() {
        if(active==null || started<0) return;
        long now=SystemClock.elapsedRealtime();
        active.duration+=Math.max(0,now-started); started=now; active.last=System.currentTimeMillis();
        persist();
    }
    void pause() { checkpoint(); started=-1; }
    void end() { pause(); active=null; activeRoom=null; }
    private void persist() {
        JSONArray a=new JSONArray();
        try { for(Entry e:entries.values()) a.put(e.json()); }
        catch(JSONException ignored) { return; }
        prefs.edit().putString("entries",a.toString()).apply();
    }
}
