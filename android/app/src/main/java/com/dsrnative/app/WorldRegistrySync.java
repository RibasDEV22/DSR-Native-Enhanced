package com.dsrnative.app;

import java.util.HashMap;
import java.util.Map;
import java.util.Arrays;
import org.json.JSONArray;
import org.json.JSONObject;

/** Versioned host-authoritative animation snapshots for the native frame bridge. */
final class WorldRegistrySync {
    static final int VERSION=2;
    private static final int MAX=64, WORDS=8;
    private String room,hostLink;
    private long next,revision,remoteRevision,received;
    private int[] local,remote;
    private long localAt;
    private long sent,accepted,rejected;
    void enter(String id){
        if(id.equals(room))return;
        suspend();room=id;revision=0;sent=accepted=rejected=0;
    }
    void suspend(){
        room=null;hostLink=null;next=remoteRevision=received=localAt=0;
        try{SettingsMenu.nativeWorldRegistrySubmit(null);}catch(UnsatisfiedLinkError ignored){}
        local=remote=null;
        // Preserve the monotonically increasing local revision on a reconnect
        // until enter() determines the room changed.
    }
    boolean due(long now){return now>=next;}
    private static boolean valid(int[] data){
        if(data==null||data.length<2||data[0]<=0||data[1]<1||data[1]>MAX||data.length!=2+data[1]*WORDS)return false;
        Map<String,Integer> seen=new HashMap<>();
        for(int i=2;i<data.length;i+=WORDS){
            int entity=data[i],event=data[i+1],type=data[i+2],flag=data[i+3],state=data[i+4],anim=data[i+5],elapsed=data[i+6],duration=data[i+7];
            if(entity<=0||event< -1||type<0||type>2||flag< -1||(type==0&&flag!=-1)||state<0||state>4||anim< -1||anim>10000000)return false;
            if(!((elapsed==-1&&duration==-1)||(anim>=0&&duration>0&&duration<=120000&&elapsed>=0&&elapsed<=duration)))return false;
            if(seen.put(key(data,i),i)!=null)return false;
        }
        return true;
    }
    private static String key(int[] d,int i){return d[i]+":"+d[i+1]+":"+d[i+2]+":"+d[i+3];}
    JSONObject tick(boolean host,int[] sample,long now){
        next=now+200;
        if(!valid(sample)){local=null;localAt=0;return null;}
        local=Arrays.copyOf(sample,sample.length);localAt=now;
        if(!host||room==null)return null;
        JSONArray values=new JSONArray();
        for(int word:sample)values.put(word);
        JSONObject out=MultiplayerClient.json("wrsv",VERSION,"room",room,"kind","snapshot",
            "revision",++revision,"build","5A797A3A5DA6C4F3","values",values);
        if(out.toString().length()>8192)return null;
        ++sent;return out;
    }
    void accept(String link,JSONObject packet,long now){
        if(room==null||!room.equals(packet.optString("room"))||!"snapshot".equals(packet.optString("kind"))||
           !"5A797A3A5DA6C4F3".equals(packet.optString("build"))){++rejected;return;}
        long rev=packet.optLong("revision",-1);
        JSONArray values=packet.optJSONArray("values");
        if(rev<=0||values==null||values.length()<2||values.length()>2+MAX*WORDS){++rejected;return;}
        int[] data=new int[values.length()];
        for(int i=0;i<data.length;i++){
            Object value=values.opt(i);
            if(!(value instanceof Integer)&&!(value instanceof Long)){++rejected;return;}
            long number=((Number)value).longValue();
            if(number<Integer.MIN_VALUE||number>Integer.MAX_VALUE){++rejected;return;}
            data[i]=(int)number;
        }
        if(!valid(data)){++rejected;return;}
        if(!link.equals(hostLink)){hostLink=link;remoteRevision=0;SettingsMenu.nativeWorldRegistrySubmit(null);}
        // An observer may be toggled or the host activity restarted. Only a
        // stale observation can establish a fresh revision baseline.
        if(now-received>3000)remoteRevision=0;
        if(rev<=remoteRevision){++rejected;return;}
        remote=data;remoteRevision=rev;received=now;++accepted;
        SettingsMenu.nativeWorldRegistrySubmit(data);
    }
    String report(long now,boolean host){
        String prefix="\nWorld Live V1 · sincronização nativa de animações";
        if(local==null||now-localAt>1500)return prefix+" · aguardando mapa / catálogo válido";
        if(host)return prefix+" · IDs "+local[1]+" · snapshots "+sent;
        if(remote==null||now-received>3000)return prefix+" · aguardando host · IDs locais "+local[1];
        if(local[0]!=remote[0])return prefix+" · mapas diferentes";
        Map<String,Integer> own=new HashMap<>();
        for(int i=2;i<local.length;i+=WORDS)own.put(key(local,i),i);
        int matched=0,stateDiff=0,animDiff=0;
        for(int i=2;i<remote.length;i+=WORDS){
            Integer j=own.get(key(remote,i));
            if(j==null)continue;
            ++matched;
            if(local[j+4]!=remote[i+4])++stateDiff;
            if(local[j+5]!=remote[i+5])++animDiff;
        }
        return prefix+" · rev "+remoteRevision+" · IDs "+matched+"/"+remote[1]+
            " (local "+local[1]+") · divergências estado "+stateDiff+" / animação "+animDiff+
            " · RX "+accepted+" / rejeitados "+rejected;
    }
}
