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
        final String id, name, difficulty, country, transport, lanAddress, server;
        final String relayRegions;
        final int ping;
        final int count, limit;
        final boolean allowInvasion, invasionOpen;

        Room(JSONObject value) throws JSONException {
            id = value.getString("id");
            name = value.getString("name");
            difficulty = value.getString("difficulty");
            country = value.optString("country", "");
            transport = value.optString("transport", "auto");
            lanAddress=value.optString("lanAddress","");
            server=RelayDirectory.regionLabel(value.optString("server", "Virginia-Server"));
            JSONArray regions=value.optJSONArray("relayRegions");StringBuilder names=new StringBuilder();
            if(regions!=null)for(int i=0;i<regions.length()&&i<6;i++){String n=regions.optString(i);if(!n.isEmpty()){if(names.length()>0)names.append(", ");names.append(RelayDirectory.regionLabel(n));}}
            relayRegions=names.toString();
            ping = value.optInt("ping", -1);
            count = value.getInt("count");
            limit = value.getInt("limit");
            allowInvasion = value.getBoolean("allowInvasion");
            invasionOpen = value.getBoolean("invasionOpen");
        }
    }

    static final class Member {
        final String id, role, name, link, transport;
        final int level;
        final boolean online;
        final boolean trickleIce, adaptiveRelay;

        Member(JSONObject value) throws JSONException {
            id = value.getString("id");
            role = value.getString("role");
            link = value.optString("link");
            transport = value.optString("transport", "");
            online = value.getBoolean("online");
            trickleIce=value.optBoolean("trickleIce",false);
            adaptiveRelay=value.optInt("adaptiveRelay",0)==1;
            JSONObject character = value.getJSONObject("character");
            name = character.getString("name");
            level = character.getInt("level");
        }
    }

    private static final class Link {
        final String generation;
        MultiplayerPeers.State state = MultiplayerPeers.State.CONNECTING;
        String diagnostic="aguardando conexão";
        boolean adaptive, assigned;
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
    private final RelayDirectory relayDirectory=new RelayDirectory(main);
    private final Map<String, Link> links = new HashMap<>();
    private final Map<Integer, String[]> pendingPeerSignals=new HashMap<>();
    private String iceReport="aguardando sessão";
    private static final long HP_TTL=3000;
    static final class Health {
        final int current,maximum; final long at;
        Health(int current,int maximum,long at){this.current=current;this.maximum=maximum;this.at=at;}
        static Health from(long raw){int hp=(int)raw,max=(int)(raw>>>32);return valid(hp,max)?new Health(hp,max,android.os.SystemClock.elapsedRealtime()):null;}
        static boolean valid(int hp,int max){return max>0 && max<=10000000 && hp>=0 && hp<=max;}
    }
    private final Map<String,Health> health=new HashMap<>();
    private String healthRoom;
    private static final int STATE_WORDS=123, STATE_SLOTS=5;
    private static final int STATE_WORDS_WITH_HINTS=STATE_WORDS+4;
    private static final int COMBAT_WORDS=64, STATE_WORDS_WITH_COMBAT=STATE_WORDS_WITH_HINTS+COMBAT_WORDS;
    private static final long STATE_TTL=1200;
    private final Map<String,PlayerState> playerStates=new HashMap<>();
    private final String[] nativeIds=new String[STATE_SLOTS];
    private final int[] nativeGenerations=new int[STATE_SLOTS];
    private int nextNativeGeneration=1, stateSeq;
    private long stateSent,stateReceived,stateInvalid,bridgeFrames;
    private String stateError="nenhum";
    private String stateRoom;
    private static final java.util.concurrent.atomic.AtomicInteger NEXT_JOIN_SPAWN=new java.util.concurrent.atomic.AtomicInteger(1);
    private String joinSpawnRoom;
    private int joinSpawnToken;
    private boolean gameplayForeground, networkNative;
    // This is a gameplay gate, not a lobby departure. Keep room, roster and ICE links.
    private String hostGateRoom;
    private boolean hostGameplaySuspended;
    private long hostReadySince=-1, nextHostGateNotice;
    private static final long HOST_READY_STABILITY_MS=750, HOST_GATE_HEARTBEAT_MS=500;
    // This belongs to the lobby admission, not the temporary P2P bridge.
    private boolean clientReturnArmed,clientReturnAdmitted;
    private final UiResearchLab gameplayNotices;
    private String noticeRoom;
    private final java.util.Set<String> announcedMembers = new java.util.HashSet<>();
    private void resetWorldNotices(){noticeRoom=null;announcedMembers.clear();}
    private void announceWorldMembers(int[] own,long now){
        if(gameplayNotices==null||room==null||!validState(own)||own[1]<=0)return;
        if(!room.id.equals(noticeRoom)){resetWorldNotices();noticeRoom=room.id;}
        Member me=member(self);if(me==null)return;
        for(Member m:members){
            if(m.id.equals(self)||!m.online||announcedMembers.contains(m.id)||linkState(m)!=MultiplayerPeers.State.CONNECTED)continue;
            PlayerState remote=playerStates.get(m.id);
            if(remote==null||now-remote.at>STATE_TTL||remote.data[0]!=own[0]||remote.data[1]<=0)continue;
            boolean localInvader="invader".equals(me.role), remoteInvader="invader".equals(m.role);
            String key;int palette,glyph;
            if("host".equals(m.role)){key="mp_notice_world_joined";palette=2;glyph=3;}
            else if(remoteInvader&&!localInvader){key="mp_notice_invader_joined";palette=1;glyph=1;}
            else if(remoteInvader){key="mp_notice_invader_ally";palette=1;glyph=1;}
            else if(localInvader){key="mp_notice_defender_joined";palette=2;glyph=3;}
            else {key="mp_notice_ally_joined";palette=3;glyph=3;}
            announcedMembers.add(m.id);
            gameplayNotices.gameplayNotice(0,Strings.t(key,m.name),palette,glyph);
        }
    }
    private String invasionRound, lastInvasionResultRound;
    // The server settles a round only after all clients advertise the native
    // bridge. Keep the round token alive after the invader's room detaches.
    private static final java.util.concurrent.atomic.AtomicInteger rewardTokens=new java.util.concurrent.atomic.AtomicInteger();
    private String rewardRound,rewardRoom,rewardAction;
    private int rewardToken;
    private boolean rewardSettled;
    private long rewardDeadline;
    private final Runnable rewardPoll=this::pollInvasionReward;
    private int[] nativeReward(int action,int souls,int humanity,int resin){
        try{
            int[] state=SettingsMenu.nativeInvasionReward(action,rewardToken,souls,humanity,resin);
            if(state!=null&&state.length==4)return state;
        }catch(UnsatisfiedLinkError unavailable){}
        return new int[]{-1,0,0,0};
    }
    private void beginRewardRound(){
        if(room==null||invasionRound==null||rewardAction!=null||invasionRound.equals(rewardRound))return;
        rewardRound=invasionRound;rewardRoom=room.id;rewardSettled=false;
        rewardToken=rewardTokens.updateAndGet(n->n==Integer.MAX_VALUE?1:n+1);
        nativeReward(1,0,0,0);
    }
    private boolean invasionRewardReady(){
        beginRewardRound();
        return invasionRound!=null&&invasionRound.equals(rewardRound)&&!rewardSettled&&rewardAction==null&&nativeReward(0,0,0,0)[0]==1;
    }
    private void receiveInvasionReward(JSONObject value){
        String round=value.optString("round"),action=value.optString("action");
        if(rewardRound==null||!rewardRound.equals(round)||!rewardRoom.equals(value.optString("room")))return;
        if("done".equals(action)||"cancel".equals(action)){
            if("cancel".equals(action))nativeReward(4,0,0,0);
            rewardSettled=true;rewardAction=null;main.removeCallbacks(rewardPoll);return;
        }
        if(rewardSettled)return;
        if("wait".equals(action)){
            if(rewardAction==null){rewardAction="wait";rewardDeadline=android.os.SystemClock.elapsedRealtime()+600000;nativeReward(5,0,0,0);}
            main.removeCallbacks(rewardPoll);main.post(rewardPoll);return;
        }
        if("loss".equals(action)){
            if(rewardAction!=null&&!"loss".equals(rewardAction))return;
            if(!"loss".equals(rewardAction))rewardDeadline=android.os.SystemClock.elapsedRealtime()+600000;
            rewardAction="loss";nativeReward(2,0,0,0);
        }else if("grant".equals(action)){
            if(rewardAction!=null&&!"wait".equals(rewardAction)&&!"grant".equals(rewardAction))return;
            int souls=value.optInt("souls",-1),humanity=value.optInt("humanity",-1),resin=value.optInt("resin",-1);
            if(souls<0||souls>999999999||humanity<1||humanity>3||resin<0||resin>1)return;
            if(!"grant".equals(rewardAction))rewardDeadline=android.os.SystemClock.elapsedRealtime()+600000;
            rewardAction="grant";nativeReward(3,souls,humanity,resin);
        }else return;
        main.removeCallbacks(rewardPoll);main.post(rewardPoll);
    }
    private void pollInvasionReward(){
        if(closed||rewardAction==null)return;
        if(android.os.SystemClock.elapsedRealtime()>=rewardDeadline){nativeReward(4,0,0,0);rewardAction=null;rewardSettled=true;return;}
        if("wait".equals(rewardAction)){main.postDelayed(rewardPoll,1000);return;}
        int[] state=nativeReward(0,0,0,0);
        boolean loss="loss".equals(rewardAction),done=state[0]==(loss?4:5);
        if(done||state[0]<0){
            send("invasion_reward_receipt",json("room",rewardRoom,"round",rewardRound,"action",rewardAction,
                "ok",done,"souls",done?state[1]:0,"humanity",done?state[2]:0,"resin",done?state[3]:0));
        }
        main.postDelayed(rewardPoll,500);
    }
    private long nextInvasionHealth;
    private boolean invasionSeenAlive, invasionDead;
    private int lastInvasionHp=-1,invasionMax;
    String invasionResultKey;
    private void setInvasionRound(String round){
        if(java.util.Objects.equals(invasionRound,round))return;
        invasionRound=round;nextInvasionHealth=0;lastInvasionHp=-1;
        invasionSeenAlive=false;invasionDead=false;invasionMax=0;
        if(round!=null){invasionResultKey=null;beginRewardRound();}
    }
    private void reportInvasionHealth(int[] own,long now){
        if(invasionRound==null||room==null)return;
        if(validState(own)){
            if(own[1]>0&&!invasionDead)invasionSeenAlive=true;
            if(own[1]==0&&invasionSeenAlive)invasionDead=true;
            invasionMax=own[2];
        }
        if(!invasionSeenAlive||invasionMax<=0)return;
        // Preserve terminal HP across respawn and reconnect, scoped to this round.
        if(!invasionDead&&!validState(own))return;
        int hp=invasionDead?0:own[1];
        if(now<nextInvasionHealth&&!(hp==0&&lastInvasionHp!=0))return;
        if(send("invasion_health",json("room",room.id,"round",invasionRound,"hp",hp,"max",invasionMax,"rewardReady",invasionRewardReady()))!=0){
            lastInvasionHp=hp;nextInvasionHealth=now+750;
        }
    }
    private void receiveInvasionResult(JSONObject value){
        String round=value.optString("round"),result=value.optString("result"),team=value.optString("team");
        if(room==null||!room.id.equals(value.optString("room"))||!round.equals(invasionRound)||
            round.equals(lastInvasionResultRound)||(!"win".equals(result)&&!"loss".equals(result)&&!"draw".equals(result)))return;
        Member me=member(self);
        if(me==null||!(("invader".equals(me.role)?"invaders":"defenders").equals(team)))return;
        lastInvasionResultRound=round;
        invasionResultKey="mp_invasion_"+team+"_"+result;
        final String key=invasionResultKey;
        final int palette="win".equals(result)?2:"loss".equals(result)?1:6;
        // Native banners are victory-specific: the losing team retains its defeat notice.
        int ticket=-1;
        if(gameplayForeground&&"win".equals(result)){
            try{ticket=SettingsMenu.nativeVictoryBanner("invaders".equals(team)?5:7);}
            catch(UnsatisfiedLinkError unavailable){ticket=-1;}
        }
        if(ticket>0)awaitVictoryBanner(ticket,key,palette,android.os.SystemClock.elapsedRealtime()+3000);
        else showInvasionFallback(key,palette);
        notifyMenu();
    }
    private void showInvasionFallback(String key,int palette){
        if(closed)return;
        if(gameplayForeground&&gameplayNotices!=null)
            gameplayNotices.gameplayNotice(1,Strings.t(key),palette,2);
        else android.widget.Toast.makeText(context,Strings.t(key),android.widget.Toast.LENGTH_LONG).show();
    }
    private void awaitVictoryBanner(int ticket,String key,int palette,long deadline){
        if(closed)return;
        int status=-1;
        try{status=SettingsMenu.nativeVictoryBanner(-ticket);}
        catch(UnsatisfiedLinkError unavailable){status=-1;}
        if(status==1)return;
        if(status<0||android.os.SystemClock.elapsedRealtime()>=deadline){showInvasionFallback(key,palette);return;}
        main.postDelayed(()->awaitVictoryBanner(ticket,key,palette,deadline),100);
    }
    private static int clientReturn(int action){
        try{return SettingsMenu.nativeClientReturn(action);}
        catch(UnsatisfiedLinkError unavailable){return 0;}
    }
    private void finishClientReturn(){
        if(!clientReturnArmed)return;
        boolean admitted=clientReturnAdmitted;
        clientReturn(admitted?2:0);
        clientReturnArmed=false;clientReturnAdmitted=false;
        if(admitted||clientReturn(-1)==5)awaitPersonalReloadNotice(android.os.SystemClock.elapsedRealtime()+90000);
    }
    private void awaitPersonalReloadNotice(long deadline){
        if(closed)return;
        if(clientReturn(-1)==5){
            if(context instanceof GameActivity&&((GameActivity)context).reloadPersonalSave())return;
            if(android.os.SystemClock.elapsedRealtime()<deadline)
                main.postDelayed(()->awaitPersonalReloadNotice(deadline),500);
            else android.widget.Toast.makeText(context,Strings.t("mp_save_restart"),android.widget.Toast.LENGTH_LONG).show();
        }else if(android.os.SystemClock.elapsedRealtime()<deadline){
            main.postDelayed(()->awaitPersonalReloadNotice(deadline),500);
        }
    }
    private void awaitClientAdmission(JSONObject data,long deadline){
        if(closed||!clientReturnArmed||clientReturnAdmitted)return;
        int stage=clientReturn(-1);
        if(stage==2&&ready()&&room==null&&request==0){
            if(!lanMode)probeRelays(false);
            command("join",data);
            if(request==0)finishClientReturn();
            return;
        }
        if(stage!=1||!ready()||android.os.SystemClock.elapsedRealtime()>=deadline){
            finishClientReturn();
            android.widget.Toast.makeText(context,Strings.t("mp_save_failed"),android.widget.Toast.LENGTH_LONG).show();
            notifyMenu();return;
        }
        main.postDelayed(()->awaitClientAdmission(data,deadline),50);
    }
    private final WorldSync worldSync=new WorldSync();
    private final CombatReceipts combatReceipts=new CombatReceipts();
    private String pvpRoom,pvpEpoch;
    private long nextPvpPoll;
    private int pvpSent,pvpReceived;
    private final Map<String,Integer> pvpSeen=new java.util.LinkedHashMap<>();
    private void enterPvp(){
        if(room.id.equals(pvpRoom))return;
        pvpRoom=room.id;pvpEpoch=java.util.UUID.randomUUID().toString();
        pvpSeen.clear();nextPvpPoll=0;pvpSent=pvpReceived=0;
    }
    private boolean pvpOpponents(Member a,Member b){
        if(a==null||b==null||!a.online||!b.online||a.id.equals(b.id))return false;
        return ("invader".equals(a.role)&&("host".equals(b.role)||"ally".equals(b.role)))||
               ("invader".equals(b.role)&&("host".equals(a.role)||"ally".equals(a.role)));
    }
    private boolean pvpMap(String id,int map,long now){
        PlayerState s=playerStates.get(id);
        return s!=null&&now-s.at<=STATE_TTL&&validState(s.data)&&s.data[0]==map&&s.data[1]>0;
    }
    private void sendPvp(Map<String,String> targets,int map,long now)throws JSONException{
        enterPvp();
        if(now<nextPvpPoll)return;
        nextPvpPoll=now+400;
        int[] raw=SettingsMenu.nativePvpReceipts();
        if(raw==null||raw.length%7!=0||raw.length>224)return;
        Map<String,JSONArray> batches=new HashMap<>();
        String relay=null;
        if(!host())for(Member m:members)if("host".equals(m.role)&&targets.containsKey(m.id)){relay=m.id;break;}
        for(int i=0;i<raw.length;i+=7){
            int slot=raw[i+2],gen=raw[i+3],before=raw[i+4],after=raw[i+5],age=raw[i+6];
            if(raw[i]<=0||raw[i+1]!=map||slot<0||slot>=STATE_SLOTS||nativeIds[slot]==null||
               nativeGenerations[slot]!=gen||before<=0||before>10000000||after<0||after>=before||age<0||age>2500)continue;
            String victim=nativeIds[slot];
            if(!pvpOpponents(member(self),member(victim))||!pvpMap(victim,map,now))continue;
            String dest=host()?victim:relay;
            if(dest==null||!targets.containsKey(dest))continue;
            JSONArray rows=batches.computeIfAbsent(dest,k->new JSONArray());
            if(rows.length()>=32)continue;
            rows.put(json("seq",raw[i],"victim",victim,"damage",before-after,"age",age));
        }
        for(Map.Entry<String,JSONArray> e:batches.entrySet()){
            JSONObject msg=json("pvpv",1,"room",room.id,"attacker",self,"epoch",pvpEpoch,"map",map,"hits",e.getValue());
            peers.sendText(java.util.Collections.singletonMap(e.getKey(),targets.get(e.getKey())),msg.toString(),n->{});
            pvpSent+=e.getValue().length();
        }
    }
    private void receivePvp(Member sender,JSONObject msg,long now)throws JSONException{
        enterPvp();
        String attacker=msg.optString("attacker",""),epoch=msg.optString("epoch","");
        int map=msg.optInt("map",0);
        JSONArray rows=msg.optJSONArray("hits");
        if(epoch.length()!=36||map<=0||rows==null||rows.length()==0||rows.length()>32||
           (host()?!sender.id.equals(attacker):!"host".equals(sender.role))||!pvpMap(attacker,map,now))return;
        Map<String,JSONArray> forward=new HashMap<>();
        for(int i=0;i<rows.length();i++){
            JSONObject row=rows.optJSONObject(i);if(row==null)continue;
            String victim=row.optString("victim","");
            int seq=row.optInt("seq",0),damage=row.optInt("damage",0),age=row.optInt("age",-1);
            if(seq<=0||damage<=0||damage>10000000||age<0||age>2500||
               !pvpOpponents(member(attacker),member(victim))||!pvpMap(victim,map,now))continue;
            if(self.equals(victim)){
                String key=attacker+":"+epoch;
                if(seq<=pvpSeen.getOrDefault(key,0))continue;
                for(int slot=0;slot<STATE_SLOTS;slot++)if(attacker.equals(nativeIds[slot])){
                    if(SettingsMenu.nativePvpSubmit(slot,nativeGenerations[slot],map,damage)){
                        if(!pvpSeen.containsKey(key)&&pvpSeen.size()>=64)pvpSeen.remove(pvpSeen.keySet().iterator().next());
                        pvpSeen.put(key,seq);pvpReceived++;
                    }
                    break;
                }
            }else if(host()){
                Member dest=member(victim);
                if(dest!=null&&linkState(dest)==MultiplayerPeers.State.CONNECTED)
                    forward.computeIfAbsent(victim,k->new JSONArray()).put(row);
            }
        }
        if(host()&&peers!=null)for(Map.Entry<String,JSONArray> e:forward.entrySet()){
            Member dest=member(e.getKey());
            if(dest!=null)peers.sendText(java.util.Collections.singletonMap(dest.id,dest.link),
                json("pvpv",1,"room",room.id,"attacker",attacker,"epoch",epoch,"map",map,"hits",e.getValue()).toString(),n->{});
        }
    }
    private final GroundItemSync groundItems=new GroundItemSync();
    private final WorldReset worldReset=new WorldReset();
    private final WorldEvents worldEvents=new WorldEvents();
    private final WorldRegistrySync worldRegistry=new WorldRegistrySync();
    private long nextWorldProbe;
    private final Map<String,Long> worldRequests=new HashMap<>();
    private long nextStateAt;
    private int stateFraction;
    private final Runnable statePoll=this::pollPlayerState;
    private static final class PlayerState {
        final int seq;final int[] data;final long at;
        PlayerState(int seq,int[] data,long at){this.seq=seq;this.data=data;this.at=at;}
    }
    private static JSONObject encodeState(JSONObject envelope,PlayerState state,boolean hostLanding){
        int[] data=state.data;
        java.nio.ByteBuffer b=java.nio.ByteBuffer.allocate(STATE_WORDS*4).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        for(int i=0;i<STATE_WORDS;i++)b.putInt(data[i]);
        put(envelope,"s",android.util.Base64.encodeToString(b.array(),android.util.Base64.NO_WRAP));
        if(data.length>=STATE_WORDS_WITH_HINTS){
            if(data[STATE_WORDS]>=0)put(envelope,"loopMask",data[STATE_WORDS]);
            if(hostLanding&&data[STATE_WORDS+1]!=Integer.MIN_VALUE)
                put(envelope,"landing",new JSONArray().put(data[STATE_WORDS+1]).put(data[STATE_WORDS+2]).put(data[STATE_WORDS+3]));
        }
        if(hostLanding&&data.length>STATE_WORDS_WITH_COMBAT&&validCheckpoint(data[STATE_WORDS_WITH_COMBAT]))
            put(envelope,"checkpoint",data[STATE_WORDS_WITH_COMBAT]);
        if(data.length>=STATE_WORDS_WITH_COMBAT){
            java.nio.ByteBuffer attack=java.nio.ByteBuffer.allocate(COMBAT_WORDS*4).order(java.nio.ByteOrder.LITTLE_ENDIAN);
            for(int i=0;i<COMBAT_WORDS;i++)attack.putInt(data[STATE_WORDS_WITH_HINTS+i]);
            put(envelope,"attack",android.util.Base64.encodeToString(attack.array(),android.util.Base64.NO_WRAP));
        }
        return envelope;
    }
    private static int[] decodeState(JSONObject envelope,boolean hostLanding){
        String encoded=envelope.optString("s");
        if(encoded.length()!=((STATE_WORDS*4+2)/3)*4)return null;
        try{
            byte[] bytes=android.util.Base64.decode(encoded,android.util.Base64.NO_WRAP);
            if(bytes.length!=STATE_WORDS*4)return null;
            java.nio.ByteBuffer b=java.nio.ByteBuffer.wrap(bytes).order(java.nio.ByteOrder.LITTLE_ENDIAN);
            int[] v=new int[STATE_WORDS_WITH_COMBAT+1];
            int checkpoint=hostLanding?envelope.optInt("checkpoint",Integer.MIN_VALUE):Integer.MIN_VALUE;
            v[STATE_WORDS_WITH_COMBAT]=validCheckpoint(checkpoint)?checkpoint:Integer.MIN_VALUE;
            for(int i=0;i<STATE_WORDS;i++)v[i]=b.getInt();
            int loops=envelope.optInt("loopMask",-1);
            v[STATE_WORDS]=loops>=0&&loops<=0x1fffffff?loops:-1;
            java.util.Arrays.fill(v,STATE_WORDS+1,STATE_WORDS_WITH_HINTS,Integer.MIN_VALUE);

            JSONArray landing=hostLanding?envelope.optJSONArray("landing"):null;
            if(landing!=null&&landing.length()==3)
                for(int i=0;i<3;i++)v[STATE_WORDS+1+i]=landing.optInt(i,Integer.MIN_VALUE);
            String attack=envelope.optString("attack","");
            if(attack.length()==((COMBAT_WORDS*4+2)/3)*4){
                try{
                    byte[] raw=android.util.Base64.decode(attack,android.util.Base64.NO_WRAP);
                    if(raw.length==COMBAT_WORDS*4){
                        java.nio.ByteBuffer ab=java.nio.ByteBuffer.wrap(raw).order(java.nio.ByteOrder.LITTLE_ENDIAN);
                        for(int i=0;i<COMBAT_WORDS;i++)v[STATE_WORDS_WITH_HINTS+i]=ab.getInt();
                        sanitizeAttack(v);
                    }
                }catch(IllegalArgumentException ignored){}
            }
            return validState(v)?v:null;
        }catch(IllegalArgumentException e){return null;}
    }
    private static boolean validCheckpoint(int id){return id==-1||(id>=1000000&&id<2000000);}
    private static void sanitizeAttack(int[] v){
        for(int at=STATE_WORDS_WITH_HINTS;at<STATE_WORDS_WITH_COMBAT;at+=8){
            boolean valid=v[at]>0&&v[at+1]>0&&v[at+2]>=0&&v[at+2]<=1500;
            for(int i=3;i<8;i++){float x=Float.intBitsToFloat(v[at+i]);valid&=Float.isFinite(x)&&x>=0f&&x<=100000f;}
            if(!valid)java.util.Arrays.fill(v,at,at+8,0);
        }
    }
    private static boolean validState(int[] v){
        if(v==null||(v.length!=STATE_WORDS_WITH_COMBAT&&v.length!=STATE_WORDS_WITH_COMBAT+1)||v[0]<=0||!Health.valid(v[1],v[2])||v[2]>1000000||
           (v[3]!=0&&v[3]!=8)||v[7]<-6400||v[7]>6400)return false;
        for(int i=4;i<7;i++)if(v[i]<-20000000||v[i]>20000000)return false;
        for(int i=8;i<37;i++)if(v[i]<-1||v[i]>0xffffff)return false;
        for(int i=37;i<57;i++)if(v[i]<-2)return false;
        if(v[68]<-1||v[68]>0xffffff||v[108]<-1||v[108]>0xffffff||v[109]<-1||v[109]>28||(v[108]<0)!=(v[109]<0))return false;
        if(v[69]!=-1){
            if(v[69]<0||v[69]>0xffff||(v[69]&255)>1)return false;
            for(int i=70;i<83;i++){float f=Float.intBitsToFloat(v[i]);if(!Float.isFinite(f)||f< -4f||f>4f)return false;}
        }
        if(v[110]!=-1&&(v[110]<0||v[110]>65535||(v[110]&255)>19||((v[110]>>8)>7&&(v[110]>>8)!=255)))return false;
        if(v[111]<-1||v[111]>0xffffff||v[112]<-1||v[112]>28||(v[111]<0)!=(v[112]<0))return false;
        for(int base=113;base<=118;base+=5){
            if(v[base]==-1){for(int k=1;k<5;k++)if(v[base+k]!=-1)return false;continue;}
            if(v[base]<0||v[base+1]<1||v[base+1]>120000||v[base]>v[base+1]+250||v[base+2]<-1||v[base+2]>4000||v[base+3]<2||v[base+3]>9||v[base+4]<0||v[base==113?108:111]<0)return false;
        }
        return (v[57]==-1&&v[58]==-1&&v[59]==-1)||
            (v[57]>=0&&v[57]<=3&&v[58]>=0&&v[58]<=1&&v[59]>=0&&v[59]<=1);
    }
    void gameplayForeground(boolean visible){
        gameplayForeground=visible;main.removeCallbacks(statePoll);
        if(!visible&&gameplayNotices!=null)gameplayNotices.clearGameplayNotices();
        if(visible){nextStateAt=0;stateFraction=0;main.post(statePoll);}else resetPlayerState();
    }
    private void resetPlayerState(){
        if(room==null)groundItems.leave();
        hostReadySince=-1;
        playerStates.clear();stateRoom=null;worldReset.suspend();worldEvents.suspend();worldRegistry.suspend();worldSync.reset();combatReceipts.suspend();worldRequests.clear();nextWorldProbe=0;
        java.util.Arrays.fill(nativeIds,null);java.util.Arrays.fill(nativeGenerations,0);
        if(networkNative){networkNative=false;try{SettingsMenu.nativeNetworkEnabled(false);}catch(UnsatisfiedLinkError ignored){}}
    }
    private boolean restBlocked(){
        if(room==null||closed||wantLeave)return false;
        // Include roster members during signaling reconnect grace, even if
        // their gameplay snapshot is missing or they are on another map.
        for(Member m:members)if("invader".equals(m.role))return true;
        return false;
    }
    private void publishInvasionRoster(){
        boolean blocked=restBlocked();
        if(blocked)worldReset.cancelPending();
        try{SettingsMenu.nativeInvasionRoster(blocked);}catch(UnsatisfiedLinkError ignored){}
    }
    private boolean stateActive(){return gameplayForeground&&healthActive()&&!hostGameplaySuspended;}
    private void scopeHostGate(){
        String id=room==null?null:room.id;
        if(java.util.Objects.equals(hostGateRoom,id))return;
        hostGateRoom=id;hostGameplaySuspended=id!=null&&host();
        hostReadySince=-1;nextHostGateNotice=0;
    }
    private void setHostGameplaySuspended(boolean suspended){
        if(hostGameplaySuspended==suspended)return;
        hostGameplaySuspended=suspended;nextHostGateNotice=0;
        if(suspended){
            // Drop native replicas, pending world operations and stale HP, not membership.
            resetPlayerState();groundItems.leave();health.clear();healthRoom=null;nextHealthSend=0;
        }
        notifyMenu();
    }
    private void broadcastHostGate(long now){
        if(!host()||room==null||peers==null||now<nextHostGateNotice)return;
        nextHostGateNotice=now+HOST_GATE_HEARTBEAT_MS;
        Map<String,String> targets=new HashMap<>();
        for(Member m:members)if(m.online&&!m.id.equals(self)&&linkState(m)==MultiplayerPeers.State.CONNECTED)targets.put(m.id,m.link);
        if(!targets.isEmpty())peers.sendText(targets,json("hgv",1,"room",room.id,"paused",hostGameplaySuspended).toString(),n->{});
    }
    private boolean hostGameplayReady(int[] own,long now){
        // HP zero is a valid loaded character (death is not the title menu).
        if(!validState(own)){
            hostReadySince=-1;setHostGameplaySuspended(true);broadcastHostGate(now);return false;
        }
        if(hostGameplaySuspended){
            if(hostReadySince<0)hostReadySince=now;
            if(now-hostReadySince>=HOST_READY_STABILITY_MS)setHostGameplaySuspended(false);
        }
        broadcastHostGate(now);return !hostGameplaySuspended;
    }
    private boolean groundNear(String id,int map,int[] data,float range){
        PlayerState p=playerStates.get(id);
        if(p==null||p.data[0]!=map||p.data[1]<=0||android.os.SystemClock.elapsedRealtime()-p.at>1500)return false;
        double distance=0;for(int i=0;i<3;i++){double delta=p.data[4+i]/1000.0-Float.intBitsToFloat(data[i]);distance+=delta*delta;}
        return Double.isFinite(distance)&&distance<=range*range;
    }
    private void pollPlayerState(){
        if(!gameplayForeground||closed)return;
        long now=android.os.SystemClock.elapsedRealtime();
        try{
            if(!gameplayForeground||!healthActive()){if(networkNative||stateRoom!=null)resetPlayerState();return;}
            scopeHostGate();
            if(!host()&&hostGameplaySuspended){if(networkNative||stateRoom!=null)resetPlayerState();return;}
            if(!room.id.equals(stateRoom)){resetPlayerState();stateRoom=room.id;}
            if(!networkNative){SettingsMenu.nativeNetworkEnabled(true);networkNative=true;}
            int[] own=SettingsMenu.nativeNetworkLocal();
            // While the host waits, enable only the empty native sampling bridge;
            // never submit peer frames, report combat or run Java world sync.
            if(host()&&!hostGameplayReady(own,now))return;
            groundItems.enter(room.id,self);
            reportInvasionHealth(own,now);
            worldSync.enter(room.id);worldReset.enter(room.id);worldEvents.enter(room.id);worldRegistry.enter(room.id);combatReceipts.enter(room.id);
            if(now>=nextWorldProbe){
                nextWorldProbe=now+500;
                int[] probe=SettingsMenu.nativeWorldProbe();
                worldSync.sample(probe);
                int map=validState(own)?own[0]:WorldSync.valid(probe)?probe[0]:0;
                int[] resetStatus=SettingsMenu.nativeWorldResetStatus();
                if(restBlocked())worldReset.observeBlocked(resetStatus);
                else worldReset.observe(self,host(),now,map,resetStatus);
            }
            if(!host()&&peers!=null){
                JSONObject req=worldSync.request(now);
                if(req!=null)for(Member m:members)if("host".equals(m.role)&&m.online&&linkState(m)==MultiplayerPeers.State.CONNECTED){
                    peers.sendText(java.util.Collections.singletonMap(m.id,m.link),req.toString(),n->{});break;
                }
            }
            if(validState(own))playerStates.put(self,new PlayerState(++stateSeq,own,now));else playerStates.remove(self);
            playerStates.entrySet().removeIf(e->now-e.getValue().at>STATE_TTL||member(e.getKey())==null||!member(e.getKey()).online);
            Map<String,String> targets=new HashMap<>();
            for(Member m:members)if(m.online&&!m.id.equals(self)&&linkState(m)==MultiplayerPeers.State.CONNECTED)targets.put(m.id,m.link);
            String groundHost=null;
            for(Member m:members)if("host".equals(m.role)){groundHost=m.id;break;}
            Map<String,String> worldAllies=new HashMap<>();
            if(host())for(Member m:members)if("ally".equals(m.role)&&targets.containsKey(m.id))worldAllies.put(m.id,m.link);
            if(host())worldRegistry.prepareRecipients(worldAllies);
            else{
                String connectedHost=null;
                for(Member m:members)if("host".equals(m.role)&&targets.containsKey(m.id)){connectedHost=m.link;break;}
                worldRegistry.maintainHostLink(connectedHost);
            }
            // Acquire/report the local world even when hosting an empty
            // room. Transmit only to authenticated connected allies.
            if(targets.isEmpty()&&worldRegistry.due(now)){
                worldRegistry.tick(host(),SettingsMenu.nativeWorldRegistrySample(),now);
            }
            if(peers!=null&&!targets.isEmpty()){
                if(worldRegistry.due(now)){
                    int[] sample=SettingsMenu.nativeWorldRegistrySample();
                    worldRegistry.tick(host(),sample,now);
                    if(host())for(Map.Entry<String,String> ally:worldAllies.entrySet()){
                        JSONObject snapshot=worldRegistry.next(ally.getKey(),ally.getValue(),now);
                        if(snapshot!=null){
                            final String id=ally.getKey(),link=ally.getValue();
                            final long rev=snapshot.optLong("revision");final int part=snapshot.optInt("part");
                            peers.sendWorld(id,link,snapshot.toString(),n->main.post(()->worldRegistry.sent(id,link,rev,part,n!=0)));
                        }
                    }else for(Member m:members)if("host".equals(m.role)&&targets.containsKey(m.id)){
                        JSONObject ack=worldRegistry.pendingAck(m.link,now);
                        if(ack!=null)peers.sendWorld(m.id,m.link,ack.toString(),n->{});
                        break;
                    }
                }
                final int[] eventStatus=SettingsMenu.nativeWorldGateStatus();
                if(host()){
                    JSONObject change=worldEvents.hostTick(eventStatus,now);
                    if(change!=null)peers.sendText(targets,change.toString(),n->{});
                }else{
                    for(Member m:members)if("host".equals(m.role)&&targets.containsKey(m.id)){
                        JSONObject update=worldEvents.clientTick(m.link,eventStatus,now);
                        if(update!=null)peers.sendText(java.util.Collections.singletonMap(m.id,m.link),update.toString(),n->{});
                        break;
                    }
                }
                JSONObject reset=restBlocked()?null:worldReset.outgoing(host(),now);
                if(reset!=null){
                    if(host()){
                        Map<String,String> remaining=worldReset.unacknowledged(targets);
                        if(!remaining.isEmpty())peers.sendText(remaining,reset.toString(),n->{});
                    }
                    else for(Member m:members)if("host".equals(m.role)&&targets.containsKey(m.id)){
                        peers.sendText(java.util.Collections.singletonMap(m.id,m.link),reset.toString(),n->{});break;
                    }
                }
                if(host()){
                    JSONArray rows=new JSONArray();
                    // The host is a gameplay participant, not just a relay.
                    PlayerState hostState=playerStates.get(self);
                    if(hostState!=null)rows.put(encodeState(json("id",self,"seq",hostState.seq,"age",now-hostState.at),hostState,true));
                    for(Member m:members){
                        if(m.id.equals(self))continue;
                        PlayerState v=playerStates.get(m.id);
                        if(m.online&&v!=null)rows.put(encodeState(json("id",m.id,"seq",v.seq,"age",now-v.at),v,false));
                    }
                    peers.sendState(targets,json("psv",3,"room",room.id,"states",rows).toString());stateSent++;
                }else if(validState(own)){
                    PlayerState v=playerStates.get(self);
                    peers.sendState(targets,encodeState(json("psv",3,"room",room.id,"seq",v.seq),v,false).toString());stateSent++;
                }
                // State is always queued first. Diagnostic receipts use only
                // spare channel capacity and are individually acknowledged.
                if(validState(own))sendPvp(targets,own[0],now);
                if(host()&&validState(own)&&combatReceipts.due(now)){
                    Map<String,JSONObject> receipts=combatReceipts.outgoing(room.id,own[0],now,
                        SettingsMenu.nativeCombatReceipts(),nativeIds,nativeGenerations,targets);
                    for(Map.Entry<String,JSONObject> e:receipts.entrySet())
                        peers.sendCombat(e.getKey(),targets.get(e.getKey()),e.getValue().toString());
                }
            }
            groundItems.tick(host(),groundHost,targets,peers,now,this::groundNear);
            final int trailer=STATE_SLOTS*(STATE_WORDS_WITH_COMBAT+3);
            int[] frame=new int[trailer+3+STATE_SLOTS+1];
            frame[trailer+3+STATE_SLOTS]=Integer.MIN_VALUE;
            for(int i=0;i<STATE_SLOTS;i++)if(nativeIds[i]!=null&&!playerStates.containsKey(nativeIds[i]))nativeIds[i]=null;
            // Reserve logical slot zero for the host on clients, even before
            // its first state arrives. Guests can never crowd out the host.
            Member sessionHost=null;
            for(Member m:members)if("host".equals(m.role)&&!m.id.equals(self)){sessionHost=m;break;}
            if(sessionHost!=null&&!sessionHost.id.equals(nativeIds[0])){
                for(int i=1;i<STATE_SLOTS;i++)if(sessionHost.id.equals(nativeIds[i]))nativeIds[i]=null;
                nativeIds[0]=sessionHost.id;
                if(nextNativeGeneration==Integer.MAX_VALUE)nextNativeGeneration=1;
                nativeGenerations[0]=nextNativeGeneration++;
            }
            for(Member m:members){
                if(m.id.equals(self)||!m.online||!playerStates.containsKey(m.id))continue;
                int slot=-1;
                for(int i=0;i<STATE_SLOTS;i++)if(m.id.equals(nativeIds[i])){slot=i;break;}
                if(slot<0)for(int i=sessionHost==null?0:1;i<STATE_SLOTS;i++)if(nativeIds[i]==null){
                    slot=i;nativeIds[i]=m.id;
                    if(nextNativeGeneration==Integer.MAX_VALUE)nextNativeGeneration=1;
                    nativeGenerations[i]=nextNativeGeneration++;break;
                }
                if(slot<0)continue;
                PlayerState v=playerStates.get(m.id);
                int at=slot*(STATE_WORDS_WITH_COMBAT+3);frame[at]=nativeGenerations[slot];frame[at+1]=v.seq;
                frame[at+2]=(int)Math.max(0,now-v.at);
                System.arraycopy(v.data,0,frame,at+3,STATE_WORDS_WITH_COMBAT);
                frame[trailer+3+slot]=nativeRole(m);
                if(slot==0&&sessionHost!=null&&m.id.equals(sessionHost.id)&&v.data.length>STATE_WORDS_WITH_COMBAT)
                    frame[trailer+3+STATE_SLOTS]=v.data[STATE_WORDS_WITH_COMBAT];
            }
            Member localMember=member(self);
            if(!room.id.equals(joinSpawnRoom)){
                joinSpawnRoom=room.id;
                joinSpawnToken=NEXT_JOIN_SPAWN.getAndIncrement();
            }
            // Only allies follow the host on admission. A background pause,
            // transient transport disconnect or state reset never rearms it.
            if(localMember!=null&&"ally".equals(localMember.role)&&sessionHost!=null&&
               sessionHost.online)
                frame[trailer]=joinSpawnToken;
            // The roster defines authority; a brief ICE/transport transition must
            // not clear native combat bindings while a valid snapshot is fresh.
            frame[trailer+1]=host()?1:0;
            frame[trailer+2]=nativeRole(localMember);
            SettingsMenu.nativeNetworkSubmit(frame);bridgeFrames++;
            announceWorldMembers(own,now);
        }catch(JSONException|RuntimeException|UnsatisfiedLinkError failure){
            stateError=failure.getClass().getSimpleName();
            android.util.Log.w("DSR-P2P","state bridge failure",failure);
            resetPlayerState();
        }
        finally{
            if(gameplayForeground&&!closed){
                long t=android.os.SystemClock.elapsedRealtime();
                if(nextStateAt==0||t-nextStateAt>166){nextStateAt=t;stateFraction=0;}
                // 1000 / 18 = 55 + 10/18 ms; carry fractional milliseconds.
                nextStateAt+=55;stateFraction+=10;
                if(stateFraction>=18){++nextStateAt;stateFraction-=18;}
                main.postDelayed(statePoll,Math.max(1,nextStateAt-t));
            }
        }
    }
    private void receiveState(Member sender,JSONObject o,long now)throws JSONException{
        if(!stateActive()||!room.id.equals(o.optString("room")))return;
        if(!room.id.equals(stateRoom)){resetPlayerState();stateRoom=room.id;}
        if(host()){
            int seq=o.getInt("seq");int[] v=decodeState(o,false);
            PlayerState old=playerStates.get(sender.id);
            if(seq<=0||v==null){stateInvalid++;return;}
            if(old==null||seq>old.seq){playerStates.put(sender.id,new PlayerState(seq,v,now));stateReceived++;}
        }else if("host".equals(sender.role)){
            JSONArray rows=o.getJSONArray("states");if(rows.length()>6)return;
            for(int i=0;i<rows.length();i++){
                JSONObject row=rows.getJSONObject(i);String id=row.getString("id");Member member=member(id);
                int seq=row.getInt("seq");long age=row.getLong("age");int[] v=decodeState(row,id.equals(sender.id));
                if(id.equals(self))continue;
                if(member==null||!member.online||seq<=0||age<0||age>STATE_TTL||v==null){stateInvalid++;continue;}
                PlayerState old=playerStates.get(id);
                if(old==null||seq>old.seq){playerStates.put(id,new PlayerState(seq,v,now-age));stateReceived++;}
            }
        }
    }
    String playerStateReport(){
        long now=android.os.SystemClock.elapsedRealtime();
        StringBuilder b=new StringBuilder("P2P transporte: ").append(stateActive()?"ativo":"inativo")
            .append(" · papel ").append(host()?"host":"cliente")
            .append(" · TX ").append(stateSent).append(" · RX ").append(stateReceived)
            .append(" · inválidos ").append(stateInvalid).append(" · JNI ").append(bridgeFrames)
            .append(" · erro ").append(stateError);
        b.append("\nSinalização: ").append(status).append(" · ").append(iceReport);
        if(room!=null)b.append("\nMundo do host: ").append(hostGameplaySuspended?"suspenso · aguardando personagem":"disponível");
        for(Member m:members){
            PlayerState v=playerStates.get(m.id);
            b.append("\nP2P ").append(m.id.equals(self)?"local":m.name).append(" · ")
                .append(m.id.equals(self)?"local":linkState(m)).append(" · ");
            Link peer=links.get(m.id);if(peer!=null)b.append(peer.diagnostic).append(" · ");
            if(v==null)b.append("sem estado");
            else b.append("mapa ").append(v.data[0]).append(" · seq ").append(v.seq)
                .append(" · idade ").append(Math.max(0,now-v.at)).append(" ms");
        }
        b.append("\nEntrada v2 · token Java ").append(joinSpawnToken).append(" · função ").append(member(self)==null?"indefinida":member(self).role);
        try { b.append("\n").append(new String(SettingsMenu.nativeNetworkReport(),java.nio.charset.StandardCharsets.UTF_8)); }
        catch (RuntimeException|UnsatisfiedLinkError failure) { b.append("\nWarp v2 · diagnóstico JNI indisponível: ").append(failure.getClass().getSimpleName()); }
        return b.append(groundItems.report()).append("\n").append(SettingsMenu.nativeGroundStatus()).append(worldSync.report(now,host())).append(worldReset.report()).append(worldEvents.report()).append(worldRegistry.report(android.os.SystemClock.elapsedRealtime(),host())).append(combatReceipts.report(host())).append("\nPvP rede · enviados ").append(pvpSent).append(" · aceitos ").append(pvpReceived).toString();
    }
    private JSONObject fallbackState(long now){
        if(!stateActive())return null;
        if(host()){
            JSONArray rows=new JSONArray();
            for(Member m:members){
                PlayerState v=playerStates.get(m.id);
                if(m.online&&v!=null&&now-v.at<=STATE_TTL)
                    rows.put(encodeState(json("id",m.id,"seq",v.seq,"age",Math.max(0,now-v.at)),v,m.id.equals(self)));
            }
            return json("psv",3,"room",room.id,"states",rows);
        }
        PlayerState own=playerStates.get(self);
        return own==null||now-own.at>STATE_TTL?null:
            encodeState(json("psv",3,"room",room.id,"seq",own.seq),own,false);
    }
    private long nextHealthSend;
    private static int nativeRole(Member member){
        if(member==null)return 0;
        switch(member.role){case "host":return 1;case "ally":return 2;case "invader":return 3;default:return 0;}
    }
    private Member member(String id){for(Member m:members)if(m.id.equals(id))return m;return null;}
    private boolean host(){Member m=member(self);return m!=null && "host".equals(m.role);}
    private boolean healthActive(){return !closed && foreground && ready() && room!=null;}
    Health healthFor(String id){
        PlayerState v=playerStates.get(id);
        if(v!=null&&android.os.SystemClock.elapsedRealtime()-v.at<=STATE_TTL)
            return new Health(v.data[1],v.data[2],v.at);
        Health hp=health.get(id);
        return hp!=null && android.os.SystemClock.elapsedRealtime()-hp.at<=HP_TTL?hp:null;
    }
    void publishHealth(long raw){
        if(!healthActive()||hostGameplaySuspended){health.clear();healthRoom=null;return;}
        if(!room.id.equals(healthRoom)){health.clear();healthRoom=room.id;nextHealthSend=0;}
        Health own=Health.from(raw);
        if(own!=null)health.put(self,own);else health.remove(self);
        long now=android.os.SystemClock.elapsedRealtime();
        if(now<nextHealthSend || peers==null)return;
        nextHealthSend=now+500;
        Map<String,String> targets=new HashMap<>();
        for(Member m:members)if(m.online && !m.id.equals(self) && linkState(m)==MultiplayerPeers.State.CONNECTED)targets.put(m.id,m.link);
        if(targets.isEmpty())return;
        if(host()){
            JSONArray rows=new JSONArray();
            for(Member m:members){Health hp=healthFor(m.id);if(m.online && hp!=null)rows.put(json("id",m.id,"hp",hp.current,"max",hp.maximum,"age",now-hp.at));}
            JSONObject message=json("hpv",1,"room",room.id,"roster",rows);
            JSONObject fallback=fallbackState(now);
            if(fallback!=null)put(message,"playerState",fallback);
            peers.sendText(targets,message.toString(),n->{});
        } else if(own!=null){
            JSONObject message=json("hpv",1,"room",room.id,"hp",own.current,"max",own.maximum);
            JSONObject fallback=fallbackState(now);
            if(fallback!=null)put(message,"playerState",fallback);
            peers.sendText(targets,message.toString(),n->{});
        }
    }
    @Override public void message(String id,String link,String text){
        main.post(()->{
            if(!healthActive() || !match(id,link) || text.length()>8192)return;
            Member sender=member(id);
            if(sender==null || !sender.online || linkState(sender)!=MultiplayerPeers.State.CONNECTED)return;
            try {
                JSONObject o=new JSONObject(text);
                // Only the authenticated host on this room's current peer link may open the gate.
                if(o.optInt("hgv")==1){
                    if(!host()&&"host".equals(sender.role)&&room.id.equals(o.optString("room"))&&o.opt("paused") instanceof Boolean){
                        scopeHostGate();setHostGameplaySuspended(o.getBoolean("paused"));
                    }
                    return;
                }
                if(hostGameplaySuspended)return;
                if(o.optInt("giv")==GroundItemSync.VERSION){
                    if(stateActive()&&room.id.equals(o.optString("room"))){
                        groundItems.enter(room.id,self);
                        groundItems.receive(host(),"host".equals(sender.role),sender.id,o,this::groundNear);
                    }
                    return;
                }
                if(o.optInt("pvpv")==1){
                    if(stateActive()&&room.id.equals(o.optString("room")))receivePvp(sender,o,android.os.SystemClock.elapsedRealtime());
                    return;
                }
                if(o.optInt("hcv")==CombatReceipts.VERSION){
                    if(!stateActive()||!room.id.equals(o.optString("room")))return;
                    combatReceipts.enter(room.id);
                    if(host())combatReceipts.acknowledge(sender.id,o);
                    else if("host".equals(sender.role)){
                        PlayerState own=playerStates.get(self);
                        if(own!=null){
                            JSONObject ack=combatReceipts.accept(room.id,sender.id,own.data[0],self,o);
                            if(ack!=null&&peers!=null)peers.sendCombat(sender.id,sender.link,ack.toString());
                        }
                    }
                    return;
                }
                if(o.optInt("wrsv")==WorldRegistrySync.VERSION){
                    if(stateActive()&&room.id.equals(o.optString("room"))){
                        worldRegistry.enter(room.id);
                        if(host()&&"ally".equals(sender.role))worldRegistry.acknowledge(sender.id,sender.link,o);
                        else if(!host()&&member(self)!=null&&"ally".equals(member(self).role)&&"host".equals(sender.role)){
                            long now=android.os.SystemClock.elapsedRealtime();
                            worldRegistry.accept(sender.link,o,now);
                            JSONObject ack=worldRegistry.pendingAck(sender.link,now);
                            if(ack!=null&&peers!=null)peers.sendWorld(sender.id,sender.link,ack.toString(),n->{});
                        }
                    }
                    return;
                }
                if(o.optInt("wev")==WorldEvents.VERSION){
                    if(!stateActive()||!room.id.equals(o.optString("room")))return;
                    worldEvents.enter(room.id);
                    long now=android.os.SystemClock.elapsedRealtime();
                    if(host()){
                        JSONObject reply=worldEvents.fromClient(sender.id,o,now);
                        if(reply!=null&&peers!=null)peers.sendText(java.util.Collections.singletonMap(sender.id,sender.link),reply.toString(),n->{});
                    }else if("host".equals(sender.role))worldEvents.fromHost(sender.link,o,now);
                    return;
                }
                if(o.optInt("wrv")==1){
                    if(!stateActive()||!room.id.equals(o.optString("room")))return;
                    worldReset.enter(room.id);
                    if(restBlocked())return;
                    if(host()&&"request".equals(o.optString("kind"))&&"ally".equals(sender.role)){
                        PlayerState own=playerStates.get(self);
                        JSONObject ack=worldReset.request(sender.id,o,own==null?0:own.data[0],android.os.SystemClock.elapsedRealtime());
                        if(ack!=null&&peers!=null)peers.sendText(java.util.Collections.singletonMap(sender.id,sender.link),ack.toString(),n->{});
                    }else if(host()&&"delivered".equals(o.optString("kind")))worldReset.delivered(sender.id,sender.link,o);
                    else if(!host()&&"host".equals(sender.role)){
                        JSONObject ack=worldReset.accept(self,o);
                        if(ack!=null&&peers!=null)peers.sendText(java.util.Collections.singletonMap(sender.id,sender.link),ack.toString(),n->{});
                    }
                    return;
                }
                if(o.optInt("wsv")==WorldSync.VERSION){
                    if(!room.id.equals(o.optString("room"))||!stateActive())return;
                    worldSync.enter(room.id);
                    long now=android.os.SystemClock.elapsedRealtime();
                    if(host()&&"probe_request".equals(o.optString("kind"))){
                        if(now-worldRequests.getOrDefault(sender.id,-10000L)<750)return;
                        worldRequests.put(sender.id,now);
                        PlayerState own=playerStates.get(self);
                        JSONObject reply=own!=null&&now-own.at<500?worldSync.reply(o,own.data):null;
                        if(reply!=null&&peers!=null)peers.sendText(java.util.Collections.singletonMap(sender.id,sender.link),reply.toString(),n->{});
                    }else if(!host()&&"host".equals(sender.role)&&"probe_snapshot".equals(o.optString("kind")))worldSync.accept(o,now);
                    return;
                }
                if(o.optInt("psv")==3){receiveState(sender,o,android.os.SystemClock.elapsedRealtime());return;}
                if(o.optInt("hpv")!=1 || !room.id.equals(o.optString("room")))return;
                JSONObject fallback=o.optJSONObject("playerState");
                if(fallback!=null&&fallback.optInt("psv")==3)
                    try{receiveState(sender,fallback,android.os.SystemClock.elapsedRealtime());}
                    catch(JSONException invalid){stateInvalid++;}
                if(!room.id.equals(healthRoom)){health.clear();healthRoom=room.id;nextHealthSend=0;}
                long now=android.os.SystemClock.elapsedRealtime();
                if(host()){
                    int hp=o.getInt("hp"),max=o.getInt("max");
                    if(Health.valid(hp,max)) health.put(id,new Health(hp,max,now));
                } else if("host".equals(sender.role)){
                    JSONArray rows=o.getJSONArray("roster");
                    if(rows.length()>16)return;
                    Map<String,Health> fresh=new HashMap<>();
                    for(int i=0;i<rows.length();i++){
                        JSONObject v=rows.getJSONObject(i);String who=v.getString("id");Member m=member(who);
                        int hp=v.getInt("hp"),max=v.getInt("max");long age=v.getLong("age");
                        if(m!=null && m.online && !who.equals(self) && age>=0 && age<=HP_TTL && Health.valid(hp,max))
                            fresh.put(who,new Health(hp,max,now-age));
                    }
                    Health own=health.get(self);health.clear();health.putAll(fresh);if(own!=null)health.put(self,own);
                }
            }catch(JSONException ignored){}
        });
    }
    private final Map<String, Integer> retries = new HashMap<>();
    private final Runnable reconnect = this::connect;
    private final Runnable handshakeTimeout = () -> {if(this.lanMode)stopLanSession("lan_connect");else disconnected(this.socket);};
    private final Runnable requestTimeout = () -> {if(this.lanMode)stopLanSession("lan_connect");else disconnected(this.socket);};
    private final Runnable heartbeat = this::keepalive;
    private final Runnable networkTick = this::publishNetworkStats;
    final DeveloperModeManager developer;
    private boolean developerResumeUnsupported;
    private final Map<String,NetworkSample> localNetwork = new HashMap<>(), roomNetwork = new HashMap<>();
    private Runnable roomEntered;
    void onRoomEntered(Runnable callback){roomEntered=callback;}
    private long networkAt;
    private int roomPing=-1;

    private Runnable listener;
    private WebSocket socket;
    private boolean lanMode,lanConnecting;
    private int lanAttempt;
    private LanLobby.Wire lanWire;
    private LanLobby.Server lanServer;
    private LanLobby.Scanner lanScanner;
    private Runnable lanPending;
    private String lanChallenge="";
    private String detectedCountry="";
    private boolean countryLookup;
    private MultiplayerPeers peers;
    boolean lanMode(){return lanMode;}
    boolean lanBusy(){return lanConnecting||lanWire!=null||room!=null;}
    String lanAddresses(){return LanLobby.addresses();}
    void lookupCountry(){
        if(lanMode||countryLookup||!detectedCountry.isEmpty())return;
        countryLookup=true;
        // Only country is requested. Do not send a location or IP in room metadata.
        Request request=new Request.Builder().url("https://ipapi.co/country/").build();
        http.newCall(request).enqueue(new okhttp3.Callback(){
            public void onFailure(okhttp3.Call c,java.io.IOException e){main.post(()->countryLookup=false);}
            public void onResponse(okhttp3.Call c,Response r){
                String code="";
                try(Response response=r){if(response.isSuccessful()&&response.body()!=null)code=response.body().string().trim().toUpperCase(java.util.Locale.ROOT);}catch(Exception ignored){}
                final String result=code;
                main.post(()->{countryLookup=false;if(LanLobby.country(result))detectedCountry=result;notifyMenu();});
            }
        });
    }
    String suggestedCountry(){if(!detectedCountry.isEmpty())return detectedCountry;String code=java.util.Locale.getDefault().getCountry();return LanLobby.country(code)?code:"";}
    boolean countryDetected(){return !detectedCountry.isEmpty();}
    void setLanMode(boolean enabled){
        if(closed||enabled==lanMode||room!=null||request!=0||lanConnecting)return;
        main.removeCallbacks(reconnect);main.removeCallbacks(handshakeTimeout);main.removeCallbacks(requestTimeout);main.removeCallbacks(heartbeat);main.removeCallbacks(networkTick);
        WebSocket old=socket;socket=null;if(old!=null)old.cancel();
        resume=null;self=null;lastDirectory="";failures=0;clearPresence();developer.lock();
        communication.resetRoom();clearLinks();rooms=Collections.emptyList();error=null;
        relayDirectory.reset(null);
        lanMode=enabled;
        if(enabled){
            status=Status.ONLINE;roomSnapshot=true;
            lanScanner=new LanLobby.Scanner(context,values->main.post(()->{
                if(closed||!lanMode||room!=null)return;
                ArrayList<Room> next=new ArrayList<>();
                for(JSONObject value:values)try{next.add(new Room(value));}catch(JSONException ignored){}
                rooms=next;notifyMenu();
            }));
        }else{
            closeLanResources();roomSnapshot=false;status=Status.OFFLINE;ensureConnection();
        }
        notifyMenu();
    }
    void lanSearch(String ip){if(lanScanner!=null)lanScanner.manual(ip);}
    private void closeLanResources(){
        ++lanAttempt;lanConnecting=false;lanPending=null;lanChallenge="";
        LanLobby.Wire w=lanWire;lanWire=null;if(w!=null)w.close();
        LanLobby.Server s=lanServer;lanServer=null;if(s!=null)s.close();
        if(lanScanner!=null){lanScanner.close();lanScanner=null;}
    }
    private void stopLanSession(String reason){
        ++lanAttempt;lanConnecting=false;lanPending=null;lanChallenge="";
        LanLobby.Wire w=lanWire;lanWire=null;if(w!=null)w.close();
        LanLobby.Server s=lanServer;lanServer=null;if(s!=null)s.close();
        main.removeCallbacks(handshakeTimeout);main.removeCallbacks(requestTimeout);main.removeCallbacks(heartbeat);main.removeCallbacks(networkTick);
        history.end();room=null;members=Collections.emptyList();request=0;wantLeave=false;self=null;restoreKey=null;
        resetWorldNotices();
        setInvasionRound(null);communication.resetRoom();clearLinks();finishClientReturn();
        status=Status.ONLINE;roomSnapshot=true;if(reason!=null)error=reason;notifyMenu();
    }
    private void startLan(String address,boolean hosting,Runnable command){
        if(!lanMode||lanConnecting||lanWire!=null)return;
        int attempt=++lanAttempt;lanConnecting=true;lanPending=command;roomSnapshot=false;status=Status.CONNECTING;error=null;
        notifyMenu();main.postDelayed(handshakeTimeout,12000);
        new Thread(()->{
            LanLobby.Server server=null;
            if(hosting)try{server=new LanLobby.Server(context);}catch(java.io.IOException e){main.post(()->{if(attempt==lanAttempt)stopLanSession("lan_bind");});return;}
            final LanLobby.Server started=server;
            main.post(()->{
                if(closed||!lanMode||attempt!=lanAttempt){if(started!=null)started.close();return;}
                lanServer=started;
                LanLobby.connect(context,hosting?"127.0.0.1":address,w->main.post(()->{
                    if(closed||attempt!=lanAttempt){w.close();return;}
                    lanWire=w;
                    if(!w.send(json("type","hello","v",VERSION,"communication",communication.hello(),"trickleIce",true,"commTrickle",true).toString()))stopLanSession("lan_connect");
                }),text->main.post(()->{if(attempt==lanAttempt&&lanWire!=null)receive(null,text);}),
                ()->main.post(()->{if(attempt==lanAttempt)stopLanSession("lan_connect");}));
            });
        },"DSR-LAN-start").start();
    }
    private String resume, lastDirectory = "";
    private int sequence, request, failures;
    private boolean foreground = true, roomSnapshot, wantLeave, closed;

    Status status = Status.OFFLINE;
    // Global lobby presence, independent of room and P2P state. -1 means unavailable.
    int onlinePlayers = -1, normalPlayers = -1, invaderPlayers = -1;
    String error, self;
    Room room;
    List<Room> rooms = Collections.emptyList();
    List<Member> members = Collections.emptyList();

    MultiplayerClient(Context context) {
        this.context = context.getApplicationContext();
        gameplayNotices = context instanceof GameActivity ? new UiResearchLab((GameActivity)context,true) : null;
        developer = new DeveloperModeManager(this.context);
        history = new MultiplayerHistory(this.context);
        communication = new MultiplayerCommunication(this.context, this);
    }

    void attach(Runnable listener) {
        this.listener = listener;
        ensureConnection();
        if(!lanMode&&!relayDirectory.fresh())probeRelays(false);
        notifyMenu();
    }

    void detach() {
        listener = null; // The view is gone, not the lobby connection.
    }

    void foreground(boolean visible) {
        foreground = visible;
        if (visible) ensureConnection();
        // Keep signaling and heartbeat alive while the activity is in the background.
    }

    void shutdown() {
        developer.lock();
        gameplayForeground(false);
        // The activity is being destroyed, not an in-game room exit.
        if(clientReturnArmed&&!clientReturnAdmitted)clientReturn(0);
        clientReturnArmed=false;clientReturnAdmitted=false;
        communication.shutdown();
        history.end();
        closed = true;
        closeLanResources();
        publishInvasionRoster();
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
        create(profile,name,password,limit,difficulty,allowInvasion,savedKey,"","auto");
    }

    void create(SaveReader.Profile profile, String name, String password, int limit, String difficulty,
                boolean allowInvasion, String savedKey,String country,String transport) {
        if (!canJoin(profile)) return;
        if (!validPassword(password) || !validText(name, 48)) { report("invalid_fields"); return; }
        if(lanMode&&lanWire==null){startLan("",true,()->create(profile,name,password,limit,difficulty,false,savedKey,country,"lan"));return;}
        invasionResultKey=null;
        restoreKey = savedKey;
        JSONObject data=json("character", identity(profile), "name", name, "password", password,
                "limit", limit, "difficulty", difficulty, "allowInvasion", lanMode?false:allowInvasion,"country",country,"transport",lanMode?"lan":transport);
        if(lanMode){if(lanServer==null){report("invalid");return;}put(data,"lanOwner",lanServer.ownerToken);}
        if(!lanMode)probeRelays(false);
        command("create",data);
    }

    void join(SaveReader.Profile profile, Room target, String password) {
        if (!canJoin(profile)) return;
        if (password != null && !validPassword(password)) { report("password"); return; }
        if(lanMode&&lanWire==null){
            if(password==null||target.lanAddress.isEmpty()){report("invalid");return;}
            startLan(target.lanAddress,false,()->join(profile,target,password));return;
        }
        restoreKey = null;
        JSONObject data = json("character", identity(profile), "room", target.id,
                "role", password == null ? "invader" : "ally");
        if(password!=null){if(lanMode)put(data,"proof",LanLobby.proof(target.id,password,lanChallenge));else put(data,"password",password);}
        invasionResultKey=null;
        clientReturnArmed=clientReturn(1)==1;
        clientReturnAdmitted=false;
        if(!clientReturnArmed){
            android.widget.Toast.makeText(context,Strings.t("mp_save_failed"),android.widget.Toast.LENGTH_LONG).show();return;
        }
        awaitClientAdmission(data,android.os.SystemClock.elapsedRealtime()+12000);
    }

    void leave() {
        if (room == null || wantLeave) return;
        history.end();
        restoreKey = null;
        wantLeave = true;
        setInvasionRound(null);
        error = null;
        room = null;
        members = Collections.emptyList();
        communication.resetRoom();
        clearLinks();
        finishClientReturn();
        if (readyForCommand() && request == 0) command("leave", new JSONObject());
        notifyMenu();
    }

    MultiplayerPeers.State linkState(Member member) {
        Link link = links.get(member.id);
        return link == null ? null : link.state;
    }

    void retry(Member member) {
        if (!ready() || linkState(member) != MultiplayerPeers.State.FAILED) return;
        Link l=links.get(member.id);
        if(l!=null&&l.adaptive){probeRelays(true);requestRelay(member.id,member.link,null,false);return;}
        retries.put(member.id, 0);
        sendRetry(member.id, member.link);
    }

    private boolean canJoin(SaveReader.Profile profile) {
        if(!ready()||room!=null||!canUse(profile))return false;
        int saveStage=clientReturn(-1);
        if(saveStage!=0){
            android.widget.Toast.makeText(context,saveStage==5?Strings.t("mp_save_restart"):"Temporary save or return in progress",android.widget.Toast.LENGTH_SHORT).show();
            return false;
        }
        return true;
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
        // Signaling/presence belongs to the launcher lifetime, not the menu or gameplay visibility.
        // Android may suspend the process; the existing reconnect path handles a lost socket.
        return !closed;
    }

    String relayServers(){return relayDirectory.display();}
    String bestRelayServer(){return relayDirectory.best();}
    void refreshRelayServers(){probeRelays(true);}
    private void probeRelays(boolean force){
        if(lanMode||status!=Status.ONLINE||!relayDirectory.available())return;
        if(!force&&relayDirectory.fresh()){send("relay_probe",json("probes",relayDirectory.results()));requestUnassigned();return;}
        relayDirectory.probe(rows->{
            if(lanMode||status!=Status.ONLINE)return;
            send("relay_probe",json("probes",rows));
            requestUnassigned();notifyMenu();
        });
        notifyMenu();
    }
    private void requestUnassigned(){
        for(Map.Entry<String,Link> e:links.entrySet()){
            Link l=e.getValue();if(l.adaptive&&!l.assigned)requestRelay(e.getKey(),l.generation,null,false);
        }
    }
    private void requestRelay(String id,String link,String avoid,boolean renew){
        if(lanMode||!readyForCommand()||!match(id,link)||!links.get(id).adaptive)return;
        JSONObject data=json("to",id,"link",link);
        if(avoid!=null)put(data,"avoid",avoid);
        if(renew)put(data,"renew",true);
        send("relay_request",data);
    }
    @Override public void relayRequest(String id,String link,String avoid,boolean renew){
        main.post(()->{if(avoid!=null)probeRelays(false);requestRelay(id,link,avoid,renew);});
    }
    private void receiveRelay(JSONObject value){
        String id=value.optString("peer");Link l=links.get(id);
        if(l==null||!l.adaptive||room==null||!room.id.equals(value.optString("room"))||value.optInt("v")!=1)return;
        l.assigned=true;
        if(peers!=null)peers.relayAssignment(id,l.generation,value);
        notifyMenu();
    }
    private void ensureConnection() {
        if (!lanMode && socket == null && active() && status != Status.INCOMPATIBLE && !main.hasCallbacks(reconnect)) connect();
    }

    private void connect() {
        if (lanMode || !active() || socket != null) return;
        status = failures == 0 ? Status.CONNECTING : Status.RECONNECTING;
        Request endpoint = new Request.Builder().url(BuildConfig.MULTIPLAYER_URL).build();
        socket = http.newWebSocket(endpoint, new WebSocketListener() {
            @Override public void onOpen(WebSocket ws, Response response) {
                main.post(() -> {
                    if (socket != ws) { ws.cancel(); return; }
                    JSONObject hello = json("type", "hello", "v", VERSION, "communication", communication.hello(),"trickleIce",true,"commTrickle",true,"adaptiveRelay",1);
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
        relayDirectory.reset(null);
        developer.lock();
        clearNetwork();
        main.removeCallbacks(networkTick);
        ws.cancel();
        main.removeCallbacks(handshakeTimeout);
        main.removeCallbacks(requestTimeout);
        main.removeCallbacks(heartbeat);
        clearPresence();
        roomSnapshot = false;
        pendingPeerSignals.clear();
        resetPlayerState();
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
        developer.lock();
        main.removeCallbacks(networkTick);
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
        clearPresence();
        rooms = Collections.emptyList();
        error = null;
        if (status != Status.INCOMPATIBLE) status = Status.OFFLINE;
    }

    private void clearLinks() {
        clearNetwork();
        if(room==null){joinSpawnRoom=null;joinSpawnToken=0;scopeHostGate();publishInvasionRoster();}
        resetPlayerState();
        health.clear();healthRoom=null;nextHealthSend=0;
        links.clear();
        pendingPeerSignals.clear();
        retries.clear();
        if (peers != null) {
            peers.shutdown();
            peers = null;
        }
    }

    private void keepalive() {
        if(developer.renewDue())restoreDeveloper();
        history.checkpoint();
        notifyMenu();
        if (status == Status.ONLINE && send("keepalive", new JSONObject()) != 0)
            main.postDelayed(heartbeat, 30000);
    }

    boolean readyForCommand() {
        return status == Status.ONLINE && roomSnapshot && (lanMode?lanWire!=null:socket!=null);
    }

    int send(String type, JSONObject message) {
        if (status != Status.ONLINE || (lanMode?lanWire==null:socket==null)) return 0;
        if (sequence == Integer.MAX_VALUE) sequence = 0;
        int id = ++sequence;
        put(message, "type", type);
        put(message, "req", id);
        if (!(lanMode?lanWire.send(message.toString()):socket.send(message.toString()))) {
            if(lanMode)stopLanSession("lan_connect");else disconnected(socket);
            return 0;
        }
        return id;
    }

    private void receive(WebSocket ws, String text) {
        if (lanMode?ws!=null||lanWire==null:socket!=ws||ws==null) return;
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
                if(lanMode)lanChallenge=value.optString("challenge");else resume = value.getString("resume");
                self = value.getString("id");
                communication.welcome(value);
                if(!lanMode){relayDirectory.reset(value.optJSONArray("relayNodes"));if(listener!=null)probeRelays(false);notifyMenu();}
                if (!value.getBoolean("resumed") && (room != null || request != 0)) report("session_expired");
                request = 0;
                main.postDelayed(heartbeat, 30000);
                main.removeCallbacks(networkTick);
                main.postDelayed(networkTick, 2000);
                if(!lanMode){developerResumeUnsupported=false;restoreDeveloper();}
                notifyMenu();
                return;
            }
            if (status != Status.ONLINE) return;
            switch (type) {
                case "relay_assignment": receiveRelay(value); break;
                case "rooms": updateRooms(text, value.getJSONArray("rooms")); break;
                case "presence": updatePresence(value); break;
                case "session": updateSession(value); break;
                case "invasion_result": receiveInvasionResult(value); break;
                case "invasion_reward": receiveInvasionReward(value); break;
                case "network_stats": receiveNetworkStats(value); break;
                case "developer_state": developer.response(value.optInt("req"),value.optBoolean("authorized"),value.optInt("ttl"),value.optString("grant",null)); break;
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
                    int ack=value.optInt("req");
                    if("error".equals(type)&&"invalid".equals(value.optString("code"))&&developer.unsupported(ack))developerResumeUnsupported=true;
                    String[] signal=pendingPeerSignals.remove(ack);
                    if(signal!=null&&match(signal[0],signal[1])&&"error".equals(type)){
                        Link peer=links.get(signal[0]);
                        peer.diagnostic="sinalização recusada: "+value.optString("code","invalid");
                        if(peers!=null && !"ice".equals(signal[2]))peers.reject(signal[0],signal[1],peer.diagnostic);
                        android.util.Log.w("DSR-P2P",peer.diagnostic);
                    }
                    communication.acknowledge(ack, "ok".equals(type));
                    if (request != 0 && request == value.optInt("req")) {
                        request = 0;
                        main.removeCallbacks(requestTimeout);
                        if ("error".equals(type)) {
                            if(room==null&&!clientReturnAdmitted)finishClientReturn();
                            restoreKey = null; report(value.optString("code", "invalid"));
                            if(lanMode&&room==null){stopLanSession(value.optString("code","invalid"));return;}
                        }
                        else error = null;
                        closeWhenIdle();
                        notifyMenu();
                    }
                    break;
                default: break;
            }
        } catch (JSONException | IllegalArgumentException invalid) {
            if(lanMode)stopLanSession("lan_connect");else disconnected(ws);
        }
    }

    private void incompatible(WebSocket ws) {
        if(lanMode){stopLanSession("lan_connect");return;}
        history.end();
        restoreKey = null;
        status = Status.INCOMPATIBLE;
        developer.lock();
        clearNetwork();
        main.removeCallbacks(networkTick);
        clearPresence();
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
        finishClientReturn();
        notifyMenu();
    }

    private void clearPresence() {
        onlinePlayers = normalPlayers = invaderPlayers = -1;
    }

    private void updatePresence(JSONObject value) {
        int online = value.optInt("online", -1);
        int normal = value.optInt("normal", -1);
        int invaders = value.optInt("invaders", -1);
        // A malformed optional statistics frame must never interrupt signaling.
        if (online < 0 || normal < 0 || invaders < 0 || (long) normal + invaders != online) return;
        if (onlinePlayers == online && normalPlayers == normal && invaderPlayers == invaders) return;
        onlinePlayers = online;
        normalPlayers = normal;
        invaderPlayers = invaders;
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
            if(lanMode){
                if(lanPending!=null){Runnable pending=lanPending;lanPending=null;lanConnecting=false;pending.run();return;}
                stopLanSession("room_closed".equals(value.optString("reason"))?"room_closed":null);return;
            }
            history.end();
            restoreKey = null;
            if ("room_closed".equals(value.optString("reason")) && room != null) error = "room_closed";
            setInvasionRound(null);
            room = null;
            members = Collections.emptyList();
            resetWorldNotices();
            wantLeave = false;
            communication.resetRoom();
            communication.syncOptions();
            clearLinks();
            finishClientReturn();
            closeWhenIdle();
            notifyMenu();
            return;
        }
        if (wantLeave) {
            if (request == 0) command("leave", new JSONObject());
            return;
        }
        Room nextRoom = new Room(value.getJSONObject("room"));
        boolean entered=room==null || !room.id.equals(nextRoom.id);
        if(entered){clearNetwork();resetWorldNotices();}
        room = nextRoom;
        if(entered && roomEntered!=null)roomEntered.run();
        JSONArray array = value.getJSONArray("members");
        List<Member> fresh = new ArrayList<>();
        for (int i = 0; i < array.length(); i++) fresh.add(new Member(array.getJSONObject(i)));
        members = fresh;
        scopeHostGate();
        // Reject resumed or unexpected guest admission without a prepared snapshot.
        Member localAdmission=member(self);
        if(localAdmission!=null&&!"host".equals(localAdmission.role)&&(!clientReturnArmed||clientReturn(-1)!=2)){
            leave();
            android.widget.Toast.makeText(context,Strings.t("mp_save_failed"),android.widget.Toast.LENGTH_LONG).show();return;
        }
        // Keep IDs across temporary offline/reconnect states; a real removal permits a new admission notice.
        announcedMembers.removeIf(id->member(id)==null);
        setInvasionRound(value.isNull("invasionRound")?null:value.optString("invasionRound",null));
        publishInvasionRoster();
        health.keySet().removeIf(id->{Member m=member(id);return m==null || !m.online;});
        for (Member member : members) if (member.id.equals(self)) {
            if(clientReturnArmed){
                if("host".equals(member.role))finishClientReturn();
                else clientReturnAdmitted=true;
            }
            history.session(room, member.role, restoreKey);
            restoreKey = null;
            break;
        }
        JSONArray config=value.getJSONArray("ice");
        int stun=0,turn=0;
        for(int i=0;i<config.length();i++){
            JSONArray urls=config.getJSONObject(i).getJSONArray("urls");
            for(int j=0;j<urls.length();j++){
                String url=urls.getString(j);
                if(url.startsWith("turn:")||url.startsWith("turns:"))turn++;
                else if(url.startsWith("stun:")||url.startsWith("stuns:"))stun++;
            }
        }
        iceReport="STUN="+stun+" · TURN="+turn;
        List<PeerConnection.IceServer> ice = loadIce(config,room.transport);
        reconcile(ice,loadIce(config,"p2p"));
        if(!lanMode&&entered)probeRelays(false);
        communication.updateSession(room.id, value.optJSONObject("communication"), ice);
        communication.syncOptions();
        notifyMenu();
    }

    private static List<PeerConnection.IceServer> loadIce(JSONArray config,String transport) throws JSONException {
        List<PeerConnection.IceServer> ice = new ArrayList<>();
        for (int i = 0; i < config.length(); i++) {
            JSONObject entry = config.getJSONObject(i);
            JSONArray urls = entry.getJSONArray("urls");
            List<String> list = new ArrayList<>();
            for (int j = 0; j < urls.length(); j++) {
                String url=urls.getString(j);
                if ("p2p".equals(transport) && (url.startsWith("turn:")||url.startsWith("turns:"))) continue;
                list.add(url);
            }
            if(list.isEmpty()) continue;
            ice.add(PeerConnection.IceServer.builder(list).setUsername(entry.optString("username"))
                    .setPassword(entry.optString("credential")).createIceServer());
        }
        return ice;
    }

    private void reconcile(List<PeerConnection.IceServer> ice,List<PeerConnection.IceServer> directIce) {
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
                health.remove(id);playerStates.remove(id);
                peers.close(id);
                ids.remove();
                retries.remove(id);
            }
        }
        for (Map.Entry<String, String> entry : active.entrySet()) {
            String id = entry.getKey(), generation = entry.getValue();
            if (match(id, generation)) continue;
            health.remove(id);playerStates.remove(id);localNetwork.remove(id);roomNetwork.remove(id);
            Link next=new Link(generation);links.put(id,next);
            if (peers == null) peers = new MultiplayerPeers(context, this);
            Member remote=member(id);
            String mode=remote!=null&&!remote.transport.isEmpty()?remote.transport:room.transport;
            next.adaptive=!lanMode&&remote!=null&&remote.adaptiveRelay&&relayDirectory.available();
            peers.open(id, generation, host, next.adaptive?directIce:ice,remote!=null&&remote.trickleIce,mode,next.adaptive);
            if(next.adaptive){
                // Both players report on the same master socket; a guest may
                // request first. Server deduplicates simultaneous requests.
                probeRelays(false);
                main.postDelayed(()->{if(match(id,generation)&&!links.get(id).assigned)requestRelay(id,generation,null,false);},host?8000:6000);
            }
        }
    }

    private boolean match(String id, String generation) {
        Link link = links.get(id);
        return link != null && link.generation.equals(generation);
    }

    @Override public void signal(String id, String link, String kind, String sdp) {
        main.post(() -> {
            if (match(id, link) && readyForCommand()){
                int req=send("signal", json("to", id, "link", link, "kind", kind, "sdp", sdp));
                if(req!=0){pendingPeerSignals.put(req,new String[]{id,link,kind});main.postDelayed(() -> pendingPeerSignals.remove(req),30000);}
            }
        });
    }

    @Override public void diagnostic(String id,String link,String detail){
        main.post(() -> {if(match(id,link)){links.get(id).diagnostic=detail;}});
    }

    @Override public void state(String id, String link, MultiplayerPeers.State state) {
        main.post(() -> {
            if (!match(id, link)) return;
            links.get(id).state = state;
            if (state != MultiplayerPeers.State.CONNECTED) {health.remove(id);playerStates.remove(id);localNetwork.remove(id);roomNetwork.remove(id);}
            if (state == MultiplayerPeers.State.CONNECTED) retries.remove(id);
            if (state == MultiplayerPeers.State.FAILED && !links.get(id).adaptive && retries.getOrDefault(id, 0) < 2) {
                retries.merge(id, 1, Integer::sum);
                main.postDelayed(() -> sendRetry(id, link), 5500);
            }
            notifyMenu();
        });
    }

    private static final class NetworkSample {
        final int ping; final String route; final long at;
        NetworkSample(int ping,String route){this.ping=ping;this.route=route;at=android.os.SystemClock.elapsedRealtime();}
        boolean fresh(){return android.os.SystemClock.elapsedRealtime()-at<10000;}
    }

    private void clearNetwork(){localNetwork.clear();roomNetwork.clear();networkAt=0;roomPing=-1;}
    int roomPing(){return networkAt>0 && android.os.SystemClock.elapsedRealtime()-networkAt<10000?roomPing:-1;}
    String peerNetwork(Member m){
        if("host".equals(m.role)) return "";
        NetworkSample s=roomNetwork.get(m.id);
        if(s==null || !s.fresh()) return "— ms";
        return s.ping+" ms";
    }
    @Override public void networkStats(String id,String link,int ping,String route){
        main.post(()->{if(match(id,link)) localNetwork.put(id,new NetworkSample(ping,route));});
    }
    private void publishNetworkStats(){
        if(status!=Status.ONLINE) return;
        if(room!=null && host() && readyForCommand()){
            JSONArray rows=new JSONArray();
            for(Map.Entry<String,NetworkSample> e:localNetwork.entrySet()){
                Link l=links.get(e.getKey());NetworkSample s=e.getValue();
                if(l!=null && l.state==MultiplayerPeers.State.CONNECTED && s.fresh())
                    rows.put(json("id",e.getKey(),"link",l.generation,"ping",s.ping,"route",s.route));
            }
            send("network_stats",json("peers",rows));
        }
        if(room!=null){if(!lanMode&&!relayDirectory.fresh()&&links.values().stream().anyMatch(l->l.adaptive&&!l.assigned))probeRelays(false);notifyMenu();}
        main.postDelayed(networkTick,2000);
    }
    private void receiveNetworkStats(JSONObject value){
        if(room==null||!room.id.equals(value.optString("room"))) return;
        JSONArray rows=value.optJSONArray("peers");
        if(rows==null||rows.length()>5) return;
        roomNetwork.clear();
        for(int i=0;i<rows.length();i++){
            JSONObject row=rows.optJSONObject(i);if(row==null)continue;
            int ping=row.optInt("ping",-1);String id=row.optString("id");
            if(ping>=0&&ping<=10000&&member(id)!=null) roomNetwork.put(id,new NetworkSample(ping,row.optString("route","unknown")));
        }
        roomPing=value.optInt("ping",-1);networkAt=android.os.SystemClock.elapsedRealtime();
        notifyMenu();
    }
    boolean unlockDeveloper(String key,java.util.function.Consumer<Boolean> callback){
        if(lanMode||!readyForCommand() || !developer.begin(callback)) return false;
        int requestId=send("developer_unlock",json("code",key));
        if(requestId==0){developer.lock();return false;}
        developer.setRequest(requestId);
        return true;
    }
    private void restoreDeveloper(){
        if(developerResumeUnsupported||status!=Status.ONLINE||socket==null||!developer.renewDue()||!developer.beginResume(allowed->notifyMenu()))return;
        int id=send("developer_resume",json("grant",developer.remembered()));
        if(id==0){developer.lock();return;}
        developer.setRequest(id);
    }
    void lockDeveloper(){
        developer.forget();developer.lock();
        if(readyForCommand())send("developer_lock",new JSONObject());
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
