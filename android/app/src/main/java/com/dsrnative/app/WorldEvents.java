package com.dsrnative.app;

import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import org.json.JSONObject;

/** Host-authoritative state for the Burgh gate, sent on the reliable P2P channel. */
final class WorldEvents {
    static final int VERSION=1, MAP=0x0a010000, EVENT=11010621;
    private String room, hostLink;
    private int revision, phase=-1, elapsed, duration, received, receivedPhase=-1, receivedElapsed, nextAckRevision;
    private long nextSnapshot, nextRequest, lastReceived, nextAck;
    private int[] status;
    private final Set<String> applied=new HashSet<>();
    private final Map<String,Long> lastRequest=new HashMap<>();

    void suspend() {
        status=null;
        hostLink=null;
        received=nextAckRevision=0;
        receivedPhase=-1;
        receivedElapsed=0;
        lastReceived=nextRequest=nextAck=nextSnapshot=0;
        applied.clear();
        lastRequest.clear();
    }

    void enter(String id) {
        if(id.equals(room))return;
        suspend();
        room=id;
        revision=0;
        phase=-1;
        elapsed=duration=0;
    }

    private JSONObject packet(String kind) {
        return MultiplayerClient.json("wev",VERSION,"room",room,"kind",kind,"map",MAP,"event",EVENT);
    }

    private boolean matches(JSONObject message) {
        return room!=null&&room.equals(message.optString("room"))&&
            message.optInt("map")==MAP&&message.optInt("event")==EVENT;
    }

    static boolean valid(int phase,int elapsed,int duration) {
        if(phase==1)return duration>0&&duration<=30000&&elapsed>=0&&elapsed<duration;
        return (phase==0||phase==2)&&elapsed==0&&duration==0;
    }

    private JSONObject snapshot(String kind) {
        if(revision<=0||!valid(phase,elapsed,duration))return null;
        if(phase==1&&(status==null||status.length!=7||status[0]!=phase))return null;
        return MultiplayerClient.json("wev",VERSION,"room",room,"kind",kind,
            "map",MAP,"event",EVENT,"revision",revision,"state",phase,"elapsed",elapsed,"duration",duration);
    }

    JSONObject hostTick(int[] nativeStatus,long now) {
        status=nativeStatus;
        if(status!=null&&status.length==7&&valid(status[0],status[1],status[2])){
            elapsed=status[1];duration=status[2];
            if(phase!=status[0]){
                phase=status[0];
                ++revision;
                applied.clear();
                nextSnapshot=now+1500;
                return snapshot("delta");
            }
        }
        if(now<nextSnapshot)return null;
        nextSnapshot=now+1500;
        return snapshot("snapshot");
    }

    JSONObject clientTick(String link,int[] nativeStatus,long now) {
        status=nativeStatus;
        bindHost(link);
        if(received>0&&now-lastReceived<4000&&status!=null&&status.length==7&&status[3]==received&&
           (nextAckRevision!=received||now>=nextAck)){
            nextAckRevision=received;
            nextAck=now+1500;
            return MultiplayerClient.json("wev",VERSION,"room",room,"kind","applied","map",MAP,"event",EVENT,"revision",received);
        }
        if((lastReceived!=0&&now-lastReceived<3000)||now<nextRequest)return null;
        nextRequest=now+1500;
        return packet("request");
    }

    private void bindHost(String link) {
        if(link.equals(hostLink))return;
        hostLink=link;
        received=nextAckRevision=0;
        receivedPhase=-1;
        receivedElapsed=0;
        lastReceived=nextRequest=nextAck=0;
        SettingsMenu.nativeWorldGateSubmit(null);
    }

    JSONObject fromClient(String member,JSONObject message,long now) {
        if(!matches(message))return null;
        String kind=message.optString("kind");
        if("applied".equals(kind)){
            if(revision>0&&message.optInt("revision")==revision)applied.add(member);
            return null;
        }
        if(!"request".equals(kind)||now-lastRequest.getOrDefault(member,-1500L)<750)return null;
        lastRequest.put(member,now);
        return snapshot("snapshot");
    }

    void fromHost(String link,JSONObject message,long now) {
        if(!matches(message))return;
        String kind=message.optString("kind");
        if(!"delta".equals(kind)&&!"snapshot".equals(kind))return;
        int rev=message.optInt("revision"),state=message.optInt("state",-1);
        int elapsed=message.optInt("elapsed",-1),duration=message.optInt("duration",-1);
        if(rev<=0||!valid(state,elapsed,duration))return;
        bindHost(link);
        if(rev<received||(rev==received&&(state!=receivedPhase||elapsed<receivedElapsed)))return;
        received=rev;
        receivedPhase=state;
        receivedElapsed=elapsed;
        lastReceived=now;
        SettingsMenu.nativeWorldGateSubmit(new int[]{MAP,EVENT,rev,state,elapsed,duration});
    }

    String report() {
        if(status==null||status.length!=7)return "\nEventos do mundo · portão do Burgo aguardando";
        String[] states={"fechado","abrindo","aberto"};
        String[] codes={"inativo","aguardando mundo","aguardando objeto/animação","publicando",
                        "aplicando","estado confirmado","restaurando estado local","aguardando espaço para fechar",
                        "rotina nativa não confirmou o estado"};
        int observed=status[4],code=status[5];
        return "\nEventos do mundo · portão do Burgo "+(observed>=0&&observed<states.length?states[observed]:"indisponível")
            +" · revisão "+Math.max(revision,received)+" · aplicação "+status[3]
            +" · "+(code>=0&&code<codes.length?codes[code]:"aguardando")
            +" · confirmações "+applied.size()+" · comandos nativos "+status[6];
    }
}
