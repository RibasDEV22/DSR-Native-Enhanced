package com.dsrnative.app;

import java.util.HashMap;
import java.util.Map;
import java.util.Arrays;
import org.json.JSONArray;
import org.json.JSONObject;

/** Complete, bounded host snapshots. A fragment is never sent to JNI alone. */
final class WorldRegistrySync {
    static final int VERSION=3;
    private static final int MAX=512, WORDS=8, PART=64;
    private static final String BUILD="5A797A3A5DA6C4F3";
    private String room,hostLink;
    private long next,revision,remoteRevision,received,localAt;
    private int[] local,remote,outbound,inbound;
    private int outPart,inPart,inParts;
    private long inRevision,inAt;
    private long sent,accepted,rejected,fragments;
    private final Map<String,String> recipients=new HashMap<>();
    void enter(String id){
        if(id.equals(room))return;
        suspend();room=id;revision=0;sent=accepted=rejected=fragments=0;
    }
    void suspend(){
        room=null;hostLink=null;next=remoteRevision=received=localAt=0;
        try{SettingsMenu.nativeWorldRegistrySubmit(null);}catch(UnsatisfiedLinkError ignored){}
        local=remote=outbound=inbound=null;outPart=inPart=inParts=0;inRevision=inAt=0;recipients.clear();
    }
    // A new ally starts a fresh complete revision rather than joining an
    // already partially transmitted snapshot. Also covers ICE reconnect.
    void prepareRecipients(Map<String,String> links){
        if(recipients.equals(links))return;
        recipients.clear();recipients.putAll(links);outbound=null;outPart=0;next=0;
    }
    boolean due(long now){return now>=next;}
    private static boolean valid(int[] data){
        if(data==null||data.length<2||data[0]<=0||data[1]<1||data[1]>MAX||data.length!=2+data[1]*WORDS)return false;
        Map<String,Integer> seen=new HashMap<>();
        for(int i=2;i<data.length;i+=WORDS){
            int entity=data[i],event=data[i+1],type=data[i+2],flag=data[i+3],state=data[i+4],anim=data[i+5],elapsed=data[i+6],duration=data[i+7];
            if(entity<=0||event< -1||type<0||type>3||flag< -1||(type==0&&flag!=-1)||
               (type==3&&(event!=-1||flag!=-1||state!=0))||state<0||state>4||anim< -1||anim>10000000)return false;
            if(!((elapsed==-1&&duration==-1)||(anim>=0&&duration>0&&duration<=120000&&elapsed>=0&&elapsed<=duration)))return false;
            if(seen.put(key(data,i),i)!=null)return false;
        }
        return true;
    }
    private static String key(int[] d,int i){return d[i]+":"+d[i+1]+":"+d[i+2]+":"+d[i+3];}
    JSONObject tick(boolean host,int[] sample,long now){
        next=now+100;
        if(!valid(sample)){local=null;localAt=0;outbound=null;return null;}
        local=Arrays.copyOf(sample,sample.length);localAt=now;
        if(!host||room==null){outbound=null;return null;}
        if(outbound==null||outbound[0]!=sample[0]){
            outbound=Arrays.copyOf(sample,sample.length);outPart=0;++revision;
        }
        int total=outbound[1],parts=(total+PART-1)/PART;
        int start=outPart*PART,rows=Math.min(PART,total-start);
        JSONArray values=new JSONArray();
        for(int i=2+start*WORDS;i<2+(start+rows)*WORDS;i++)values.put(outbound[i]);
        JSONObject out=MultiplayerClient.json("wrsv",VERSION,"room",room,"kind","snapshot",
            "revision",revision,"build",BUILD,"map",outbound[0],"total",total,"part",outPart,"parts",parts,"values",values);
        if(out.toString().length()>8192){outbound=null;return null;}
        if(++outPart==parts){outbound=null;++sent;next=now+200;}
        return out;
    }
    void accept(String link,JSONObject packet,long now){
        if(room==null||!room.equals(packet.optString("room"))||!"snapshot".equals(packet.optString("kind"))||
           !BUILD.equals(packet.optString("build"))){++rejected;return;}
        long rev=packet.optLong("revision",-1);
        int map=packet.optInt("map",0),total=packet.optInt("total",-1),part=packet.optInt("part",-1),parts=packet.optInt("parts",-1);
        JSONArray values=packet.optJSONArray("values");
        if(rev<=0||map<=0||total<1||total>MAX||parts!=(total+PART-1)/PART||part<0||part>=parts||
           values==null||values.length()!=Math.min(PART,total-part*PART)*WORDS){++rejected;return;}
        if(!link.equals(hostLink)){
            hostLink=link;remoteRevision=received=0;remote=inbound=null;SettingsMenu.nativeWorldRegistrySubmit(null);
        }
        // Revisions never roll back on the same authenticated link.
        if(inbound!=null&&now-inAt>2500)inbound=null;
        if(rev<=remoteRevision){++rejected;return;}
        if(part==0){
            if(inbound!=null&&rev<inRevision){++rejected;return;}
            inbound=new int[2+total*WORDS];inbound[0]=map;inbound[1]=total;
            inRevision=rev;inPart=0;inParts=parts;inAt=now;
        }
        if(inbound==null||inRevision!=rev||inPart!=part||inParts!=parts||inbound[0]!=map||inbound[1]!=total){
            ++rejected;return;
        }
        for(int i=0;i<values.length();i++){
            Object value=values.opt(i);
            if(!(value instanceof Integer)&&!(value instanceof Long)){++rejected;inbound=null;return;}
            long number=((Number)value).longValue();
            if(number<Integer.MIN_VALUE||number>Integer.MAX_VALUE){++rejected;inbound=null;return;}
            inbound[2+part*PART*WORDS+i]=(int)number;
        }
        ++fragments;
        if(++inPart<inParts)return;
        int[] data=inbound;inbound=null;
        if(!valid(data)){++rejected;return;}
        remote=data;remoteRevision=rev;received=now;++accepted;
        SettingsMenu.nativeWorldRegistrySubmit(data);
    }
    String report(long now,boolean host){
        String prefix="\nWorld Live V3 · snapshots completos";
        if(local==null||now-localAt>1500)return prefix+" · aguardando catálogo local · RX "+accepted+" · fragmentos "+fragments;
        if(host)return prefix+" · IDs "+local[1]+" · snapshots preparados "+sent;
        if(remote==null||now-received>3000)return prefix+" · aguardando snapshot completo · IDs locais "+local[1]+" · fragmentos "+fragments;
        if(local[0]!=remote[0])return prefix+" · snapshot recebido para outro mapa";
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
            " · RX "+accepted+" · fragmentos "+fragments+" / rejeitados "+rejected;
    }
}
