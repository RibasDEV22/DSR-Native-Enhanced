package com.dsrnative.app;

import java.util.*;
import org.json.JSONArray;
import org.json.JSONObject;

/** Per-peer frozen snapshots. Receipt ACK, JNI acceptance and physical convergence are separate. */
final class WorldRegistrySync {
    static final int VERSION=5;
    private static final int MAX=512,WORDS=10,PART=48;
    private static final String BUILD="5A797A3A5DA6C4F3";
    private String room,hostLink;
    private long next,revision,remoteRevision,received,localAt,inRevision,inAt,nextAck;
    private int[] local,remote,inbound;
    private boolean[] partsSeen;
    private int inCount,nativeResult;
    private long sent,accepted,rejected,fragments,acked,retries,bufferRejected,receivedAck,queuedTimeout,staleSamples;
    private String lastReject="—";
    private static final class Transfer {
        final String link;
        int[] data;
        long revision,started,nextStart,queuedAt,receiptRevision,nativeRevision;
        int receiptMap;
        int part;
        boolean waiting,queued;
        Transfer(String link){this.link=link;}
    }
    private final Map<String,Transfer> transfers=new HashMap<>();
    void enter(String id){
        if(id.equals(room))return;
        suspend();room=id;sent=accepted=rejected=fragments=acked=retries=bufferRejected=receivedAck=queuedTimeout=staleSamples=0;lastReject="—";
    }
    void suspend(){
        room=null;hostLink=null;next=remoteRevision=received=localAt=nextAck=0;inRevision=inAt=0;
        try{SettingsMenu.nativeWorldRegistrySubmit(null);}catch(UnsatisfiedLinkError ignored){}
        local=remote=inbound=null;partsSeen=null;inCount=0;nativeResult=0;transfers.clear();
    }
    void prepareRecipients(Map<String,String> links){
        transfers.entrySet().removeIf(e->!e.getValue().link.equals(links.get(e.getKey())));
        for(Map.Entry<String,String> e:links.entrySet())transfers.computeIfAbsent(e.getKey(),k->new Transfer(e.getValue()));
    }
    boolean due(long now){return now>=next;}
    static boolean valid(int[] data){
        if(data==null||data.length<2||data[0]<=0||data[1]<0||data[1]>MAX||data.length!=2+data[1]*WORDS)return false;
        Set<String> seen=new HashSet<>();
        for(int i=2;i<data.length;i+=WORDS){
            int entity=data[i],event=data[i+1],type=data[i+2],flag=data[i+3],state=data[i+4],anim=data[i+5],elapsed=data[i+6],duration=data[i+7],activation=data[i+8],flagState=data[i+9];
            if(entity<=0||event< -1||type<0||type>3||flag< -1||(type==0&&flag!=-1)||
               (type==3?(event!=-1||flag!=-1||state!=0||activation!=-1):(activation<0||activation>=512))||
               flagState< -1||flagState>1||(flagState!=-1&&(flag<0||(type!=1&&type!=2)))||
               state<0||state>4||anim< -1||anim>10000000)return false;
            if(!((elapsed==-1&&duration==-1)||(anim>=0&&duration>0&&duration<=120000&&elapsed>=0&&elapsed<=duration)))return false;
            if(!seen.add(key(data,i)))return false;
        }
        return true;
    }
    private static String key(int[] d,int i){return d[i]+":"+d[i+1]+":"+d[i+2]+":"+d[i+3]+":"+d[i+8];}
    private static int parts(int n){return Math.max(1,(n+PART-1)/PART);}
    void tick(boolean host,int[] sample,long now){
        next=now+120;
        if(valid(sample)){
            if(host)for(Transfer t:transfers.values())if(t.data!=null&&t.data[0]!=sample[0]){t.data=null;t.queued=t.waiting=false;}
            local=Arrays.copyOf(sample,sample.length);localAt=now;
        }else{
            // Do not advertise the previous map while the native catalog
            // reports a loading/reset gap. Cancel its outstanding transfers.
            local=null;localAt=0;++staleSamples;
            if(host)for(Transfer t:transfers.values()){t.data=null;t.queued=t.waiting=false;}
        }
        if(!host&&remote!=null){
            boolean ready=local!=null&&now-localAt<=500&&local[0]==remote[0]&&now-received<5000;
            if(!ready&&nativeResult==1){SettingsMenu.nativeWorldRegistrySubmit(null);nativeResult=0;}
            if(ready&&nativeResult!=1){nativeResult=SettingsMenu.nativeWorldRegistrySubmit(remote);nextAck=0;}
        }
    }
    JSONObject next(String id,String link,long now){
        Transfer t=transfers.get(id);
        if(room==null||t==null||!t.link.equals(link))return null;
        if(t.data!=null&&now-t.started>5000){t.data=null;t.waiting=t.queued=false;}
        if(t.queued){
            // A missing worker callback must not stall a peer for 5 s.
            if(now-t.queuedAt<=1000)return null;
            t.data=null;t.queued=t.waiting=false;++queuedTimeout;
        }
        if(t.data==null){
            if(local==null||now-localAt>500||now<t.nextStart)return null;
            t.data=Arrays.copyOf(local,local.length);t.revision=++revision;t.part=0;t.waiting=false;t.started=now;
        }else if(t.waiting){
            if(now<t.nextStart)return null;
            t.part=0;t.waiting=false;++retries;
        }
        int total=t.data[1],start=t.part*PART,rows=Math.min(PART,total-start);
        JSONArray values=new JSONArray();
        for(int i=2+start*WORDS;i<2+(start+rows)*WORDS;i++)values.put(t.data[i]);
        JSONObject packet=MultiplayerClient.json("wrsv",VERSION,"room",room,"kind","snapshot",
            "revision",t.revision,"build",BUILD,"map",t.data[0],"total",total,"part",t.part,"parts",parts(total),"values",values);
        t.queued=true;t.queuedAt=now;return packet;
    }
    void sent(String id,String link,long rev,int part,boolean ok){
        Transfer t=transfers.get(id);
        if(t==null||!t.link.equals(link)||t.data==null||t.revision!=rev||t.part!=part)return;
        t.queued=false;if(!ok){++bufferRejected;return;}
        ++sent;
        if(++t.part==parts(t.data[1])){t.waiting=true;t.nextStart=android.os.SystemClock.elapsedRealtime()+700;}
    }
    void acknowledge(String id,String link,JSONObject packet){
        Transfer t=transfers.get(id);
        if(t==null||!t.link.equals(link)||!"ack".equals(packet.optString("kind"))||
           !BUILD.equals(packet.optString("build"))||!room.equals(packet.optString("room")))return;
        long rev=packet.optLong("revision",-1);int map=packet.optInt("map",0),nativeState=packet.optInt("native",-99);
        if(rev<=0||map<=0||nativeState< -2||nativeState>1)return;
        // Older V5 peers send only native=1. Updated peers acknowledge
        // complete validated bytes even while waiting for their map.
        if(nativeState!=1&&!packet.optBoolean("complete",false))return;
        if(t.data!=null&&rev==t.revision&&map==t.data[0]&&t.waiting){
            t.receiptRevision=rev;t.receiptMap=map;++receivedAck;
            t.data=null;t.waiting=t.queued=false;t.nextStart=android.os.SystemClock.elapsedRealtime()+350;
        }
        if(nativeState==1&&rev==t.receiptRevision&&map==t.receiptMap&&t.nativeRevision!=rev){
            t.nativeRevision=rev;++acked;
        }
    }
    void accept(String link,JSONObject packet,long now){
        if(room==null||!room.equals(packet.optString("room"))||!"snapshot".equals(packet.optString("kind"))||
           !BUILD.equals(packet.optString("build"))){++rejected;lastReject="sala/tipo/build";return;}
        long rev=packet.optLong("revision",-1);
        int map=packet.optInt("map",0),total=packet.optInt("total",-1),part=packet.optInt("part",-1),np=packet.optInt("parts",-1);
        JSONArray values=packet.optJSONArray("values");
        if(rev<=0||map<=0||total<0||total>MAX||np!=parts(total)||part<0||part>=np||
           values==null||values.length()!=Math.min(PART,total-part*PART)*WORDS){++rejected;lastReject="fragmento inválido";return;}
        if(!link.equals(hostLink)){
            hostLink=link;remoteRevision=received=0;remote=inbound=null;partsSeen=null;nativeResult=0;inRevision=0;nextAck=0;
            SettingsMenu.nativeWorldRegistrySubmit(null);
        }
        if(rev<remoteRevision||rev<inRevision){++rejected;return;}
        if(rev==remoteRevision&&remote!=null){
            if(remote[0]==map&&remote[1]==total)nextAck=0;
            else{++rejected;lastReject="revisão conflitante";}
            return;
        }
        if(inbound==null||inRevision!=rev||now-inAt>5000){
            inbound=new int[2+total*WORDS];inbound[0]=map;inbound[1]=total;
            partsSeen=new boolean[np];inCount=0;inRevision=rev;inAt=now;
        }
        if(inbound[0]!=map||inbound[1]!=total||partsSeen.length!=np){++rejected;return;}
        for(int i=0;i<values.length();i++){
            Object value=values.opt(i);
            if(!(value instanceof Integer)&&!(value instanceof Long)){++rejected;return;}
            long number=((Number)value).longValue();
            if(number<Integer.MIN_VALUE||number>Integer.MAX_VALUE){++rejected;return;}
            int ix=2+part*PART*WORDS+i;
            if(partsSeen[part]&&inbound[ix]!=(int)number){++rejected;return;}
            if(!partsSeen[part])inbound[ix]=(int)number;
        }
        ++fragments;
        if(!partsSeen[part]){partsSeen[part]=true;++inCount;}
        if(inCount<np)return;
        int[] data=inbound;inbound=null;partsSeen=null;
        if(!valid(data)){++rejected;lastReject="catálogo inválido";return;}
        remote=data;remoteRevision=rev;received=now;++accepted;nextAck=0;
        if(local!=null&&now-localAt<=500&&local[0]==data[0]){
            nativeResult=SettingsMenu.nativeWorldRegistrySubmit(data);
        }else{
            SettingsMenu.nativeWorldRegistrySubmit(null);nativeResult=0;
        }
    }
    JSONObject pendingAck(String link,long now){
        if(room==null||remote==null||!link.equals(hostLink)||now<nextAck||now-received>5000)return null;
        nextAck=now+700;
        return MultiplayerClient.json("wrsv",VERSION,"kind","ack","room",room,"build",BUILD,
            "revision",remoteRevision,"map",remote[0],"complete",true,"native",nativeResult);
    }
    String report(long now,boolean host){
        String prefix="\nWorld Live V4.3 · protocolo "+VERSION+" · estado temporário (sem aplicação física)";
        if(host)return prefix+" · catálogo "+(local==null?"—":local[1])+" · fragmentos TX "+sent+" · ACK recebimento "+receivedAck+" · ACK JNI "+acked+" · retries "+retries+" · buffer recusou "+bufferRejected+
            " · timeout fila "+queuedTimeout+" · amostras indisponíveis "+staleSamples;
        String stage=remote==null?"aguardando snapshot":local==null||now-localAt>500||local[0]!=remote[0]?"aguardando mapa local":nativeResult==1?"overlay recebido, aplicação bloqueada":"aguardando JNI";
        return prefix+" · inicial "+stage+" · catálogo "+(local==null?"—":local[1])+" · RX "+accepted+" · fragmentos "+fragments+" · rejeitados "+rejected+
            " · revisão "+remoteRevision+" · JNI "+nativeResult+" · idade ms "+(received==0?-1:now-received)+
            " · mapa host "+(remote==null?"—":remote[0])+" · mapa local "+(local==null?"—":local[0])+" · última rejeição "+lastReject;
    }
}
