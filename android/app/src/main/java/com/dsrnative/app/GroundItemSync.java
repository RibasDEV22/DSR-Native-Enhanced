package com.dsrnative.app;

import org.json.JSONArray;
import org.json.JSONObject;
import org.json.JSONException;
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.HashMap;
import java.util.Map;
import java.util.ArrayList;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicInteger;

/** Main-thread room ledger. Only the host allocates revisions and serializes claims.
 * Native handles never leave the native runtime. Repeated messages are idempotent. */
final class GroundItemSync {
    static final int VERSION=1, PAYLOAD=31, ROW=41, LIMIT=192;
    interface Near {boolean test(String member,int map,int[] data,float range);}
    private static final AtomicInteger SESSIONS=new AtomicInteger();
    private String room,self,epoch,hostEpoch;
    private boolean activated,authorityLost;
    private int session,nextRemote=-1,cursor,eventCursor;
    private long next;
    private final Map<String,Drop> ledger=new LinkedHashMap<>();
    private final Map<Integer,String> localKeys=new HashMap<>();
    private final Map<String,Integer> tokens=new HashMap<>();
    private final Map<String,Drop> pending=new HashMap<>();
    private int offers,requests,receipts,invalid,uncertain;
    private static final class Drop {
        String key,winner="";
        int map,rev=1;
        int[] data;
        boolean gone,frozen;
        Drop(String key,int map,int[] data){this.key=key;this.map=map;this.data=data;}
    }
    void enter(String room,String self){
        if(room.equals(this.room)&&self.equals(this.self))return;
        leave();this.room=room;this.self=self;session=SESSIONS.incrementAndGet();epoch=UUID.randomUUID().toString();
    }
    private void activate(){if(!activated&&!authorityLost){activated=true;SettingsMenu.nativeGroundSession(session);}
    }
    void leave(){
        if(room==null)return;
        SettingsMenu.nativeGroundSession(0);room=null;self=null;epoch=null;hostEpoch=null;activated=false;authorityLost=false;session=0;next=0;cursor=0;eventCursor=0;nextRemote=-1;
        ledger.clear();tokens.clear();localKeys.clear();pending.clear();
    }
    private static int[] words(JSONArray a,int n)throws JSONException{
        if(a==null||a.length()!=n)return null;
        int[] data=new int[n];
        for(int i=0;i<n;i++){long v=a.getLong(i);if(v<Integer.MIN_VALUE||v>Integer.MAX_VALUE)return null;data[i]=(int)v;}
        return data;
    }
    private static JSONArray array(int[] a){JSONArray b=new JSONArray();for(int v:a)b.put(v);return b;}
    private static boolean validMap(int map){
        if((map&65535)!=0)return false;
        switch(map>>>16){case 0xa00:case 0xa01:case 0xa02:case 0xb00:case 0xc00:case 0xc01:case 0xd00:case 0xd01:case 0xd02:case 0xe00:case 0xe01:case 0xf00:case 0xf01:case 0x1000:case 0x1100:case 0x1200:case 0x1201:return true;default:return false;}
    }
    private static boolean valid(int map,int[] p){
        if(!validMap(map)||p==null||p.length!=PAYLOAD||p[6]<1||p[6]>6)return false;
        for(int i=0;i<4;i++){float f=Float.intBitsToFloat(p[i]);if(!Float.isFinite(f)||Math.abs(f)>20000)return false;}
        float radius=Float.intBitsToFloat(p[5]);if(!Float.isFinite(radius)||radius<=0||radius>10)return false;
        for(int i=0;i<p[6];i++){
            int at=7+i*4,cat=p[at]>>>28;
            if((cat!=0&&cat!=1&&cat!=2&&cat!=4)||(p[at]&0xfffffff)==0xfffffff||p[at+1]!=-1||p[at+2]<1||p[at+2]>9999||p[at+3]<-1||p[at+3]>1000000)return false;
        }
        return true;
    }
    private JSONObject envelope(String kind)throws JSONException{return new JSONObject().put("giv",VERSION).put("room",room).put("kind",kind);}
    private String key(int token){
        if(token>0){
            String key=localKeys.get(token);
            if(key==null){key=self+"/"+UUID.randomUUID();localKeys.put(token,key);tokens.put(key,token);}
            return key;
        }
        for(Map.Entry<String,Integer> e:tokens.entrySet())if(e.getValue()==token)return e.getKey();
        return null;
    }
    private void apply(Drop d){
        Integer token=tokens.get(d.key);
        if(token==null){if(tokens.size()>=LIMIT)return;token=nextRemote--;tokens.put(d.key,token);}
        int[] command=new int[35];
        command[0]=token;command[1]=d.map;command[2]=d.rev;
        command[3]=d.gone?4:d.winner.isEmpty()?1:d.winner.equals(self)&&!d.frozen?3:2;
        System.arraycopy(d.data,0,command,4,PAYLOAD);
        SettingsMenu.nativeGroundSubmit(session,command);
    }
    private void rejectLocal(String key){
        Drop d=pending.get(key);Integer token=tokens.get(key);
        if(d==null||token==null||token<=0||ledger.containsKey(key))return;
        int[] command=new int[35];command[0]=token;command[1]=d.map;command[2]=1;command[3]=5;
        System.arraycopy(d.data,0,command,4,PAYLOAD);
        if(SettingsMenu.nativeGroundSubmit(session,command)){pending.remove(key);tokens.remove(key);localKeys.remove(token);}
    }
    private void offer(String sender,String key,int map,int[] data,Near near){
        if(key==null||!key.startsWith(sender+"/")||key.length()>180||!valid(map,data)){invalid++;return;}
        if(ledger.containsKey(key))return;
        if(ledger.size()>=LIMIT){if(sender.equals(self))rejectLocal(key);return;}
        if(!near.test(sender,map,data,12f))return;
        ledger.put(key,new Drop(key,map,data));pending.remove(key);offers++;
    }
    private void claim(String sender,String key,int rev,Near near){
        Drop d=ledger.get(key);
        if(d==null||d.gone||d.frozen||d.rev!=rev||!d.winner.isEmpty()||!near.test(sender,d.map,d.data,5f))return;
        d.winner=sender;d.rev++;requests++;
    }
    private void receipt(String sender,String key,int rev,int[] accepted,boolean failed){
        Drop d=ledger.get(key);
        if(d==null||d.gone||d.frozen||d.rev!=rev||!sender.equals(d.winner))return;
        if(failed){d.frozen=true;d.rev++;uncertain++;return;}
        if(accepted==null||accepted.length!=6){invalid++;return;}
        int[] remain=d.data.clone();Arrays.fill(remain,7,remain.length,0);int n=0;
        for(int i=0;i<6;i++){
            int qty=i<d.data[6]?d.data[9+i*4]:0;
            if(accepted[i]<0||accepted[i]>qty){invalid++;return;}
            if(qty>accepted[i]){
                int dst=7+4*n++,src=7+4*i;
                System.arraycopy(d.data,src,remain,dst,4);remain[dst+2]=qty-accepted[i];
            }
        }
        d.rev++;d.winner="";d.gone=n==0;
        if(n>0){remain[6]=n;d.data=remain;}
        receipts++;
    }
    private void send(MultiplayerPeers peers,Map<String,String> targets,JSONObject value){
        if(peers!=null&&!targets.isEmpty())peers.sendText(targets,value.toString(),n->{});
    }
    void tick(boolean host,String hostId,Map<String,String> targets,MultiplayerPeers peers,long now,Near near)throws JSONException{
        if(room==null||authorityLost||now<next)return;next=now+300;
        if(host)activate();
        if(!activated)return;
        Map<String,String> upstream=hostId!=null&&targets.containsKey(hostId)?Collections.singletonMap(hostId,targets.get(hostId)):Collections.emptyMap();
        int[] rows=SettingsMenu.nativeGroundPoll(session);
        JSONArray events=new JSONArray();
        if(rows!=null&&rows.length%ROW==0&&rows.length<=LIMIT*ROW&&rows.length>0){
            int total=rows.length/ROW, count=Math.min(8,total);
            for(int j=0;j<count;j++){
                int at=((eventCursor+j)%total)*ROW;
                int token=rows[at],map=rows[at+1],rev=rows[at+2],phase=rows[at+3];
                String key=key(token);if(key==null)continue;
                int[] data=Arrays.copyOfRange(rows,at+10,at+ROW);
                if(!valid(map,data))continue;
                if(phase==1){
                    pending.put(key,new Drop(key,map,data));
                    if(host)offer(self,key,map,data,near);
                    else events.put(new JSONObject().put("kind","offer").put("key",key).put("map",map).put("p",array(data)));
                }else if(phase==3){
                    if(host)claim(self,key,rev,near);
                    else events.put(new JSONObject().put("kind","claim").put("key",key).put("rev",rev));
                }else if(phase==4||phase==5){
                    int[] accepted=Arrays.copyOfRange(rows,at+4,at+10);
                    if(host)receipt(self,key,rev,accepted,phase==5);
                    else events.put(new JSONObject().put("kind","receipt").put("key",key).put("rev",rev).put("accepted",array(accepted)).put("failed",phase==5));
                }
            }
            eventCursor=(eventCursor+count)%total;
        }
        if(host){
            ArrayList<Drop> all=new ArrayList<>(ledger.values());
            JSONArray packet=new JSONArray();
            int count=Math.min(8,all.size());
            for(int i=0;i<count;i++){
                Drop d=all.get((cursor+i)%all.size());
                packet.put(new JSONObject().put("key",d.key).put("map",d.map).put("rev",d.rev)
                    .put("winner",d.winner).put("gone",d.gone).put("frozen",d.frozen).put("p",array(d.data)));
            }
            if(!all.isEmpty())cursor=(cursor+count)%all.size();
            // Empty state packets also negotiate feature support and authority identity.
            send(peers,targets,envelope("state").put("epoch",epoch).put("rows",packet).put("full",ledger.size()>=LIMIT));
        }else if(events.length()>0)send(peers,upstream,envelope("events").put("epoch",hostEpoch).put("rows",events));
        for(Drop d:ledger.values())apply(d);
    }
    private void event(String sender,JSONObject o,Near near)throws JSONException{
        String kind=o.optString("kind"),key=o.optString("key");
        if("offer".equals(kind))offer(sender,key,o.optInt("map"),words(o.optJSONArray("p"),PAYLOAD),near);
        else if("claim".equals(kind))claim(sender,key,o.optInt("rev"),near);
        else if("receipt".equals(kind))receipt(sender,key,o.optInt("rev"),words(o.optJSONArray("accepted"),6),o.optBoolean("failed"));
    }
    void receive(boolean host,boolean senderHost,String sender,JSONObject o,Near near)throws JSONException{
        if(room==null||authorityLost||!room.equals(o.optString("room")))return;
        String kind=o.optString("kind"),incomingEpoch=o.optString("epoch");
        if(host){
            if(!epoch.equals(incomingEpoch)||!"events".equals(kind))return;
            JSONArray rows=o.optJSONArray("rows");if(rows==null||rows.length()>8)return;
            for(int i=0;i<rows.length();i++)event(sender,rows.getJSONObject(i),near);
        }else if(senderHost&&"state".equals(kind)){
            if(incomingEpoch.isEmpty()||incomingEpoch.length()>64)return;
            if(hostEpoch!=null&&!hostEpoch.equals(incomingEpoch)){
                authorityLost=true;activated=false;SettingsMenu.nativeGroundSession(0);uncertain++;return;
            }
            hostEpoch=incomingEpoch;activate();
            JSONArray rows=o.optJSONArray("rows");if(rows==null||rows.length()>8)return;
            for(int i=0;i<rows.length();i++){
                JSONObject row=rows.getJSONObject(i);String k=row.optString("key"),winner=row.optString("winner");
                int map=row.optInt("map"),rev=row.optInt("rev");int[] data=words(row.optJSONArray("p"),PAYLOAD);
                if(k.isEmpty()||k.length()>180||winner.length()>180||rev<=0||!valid(map,data))continue;
                Drop old=ledger.get(k);if(old!=null&&(rev<=old.rev||old.gone||old.map!=map))continue;
                if(old==null&&ledger.size()>=LIMIT)continue;
                Drop d=new Drop(k,map,data);d.rev=rev;d.winner=winner;d.gone=row.optBoolean("gone");d.frozen=row.optBoolean("frozen");
                ledger.put(k,d);pending.remove(k);apply(d);
            }
            // Do not locally reject offers just because the ledger is full: a
            // delayed batch may still contain our accepted key. Leave pending
            // until that key is acknowledged or the room ends.
        }
    }
    String report(){int live=0,locked=0;for(Drop d:ledger.values())if(!d.gone){live++;if(!d.winner.isEmpty())locked++;}
        return "\nItens rede · "+(authorityLost?"autoridade perdida":activated?"ativo":"aguardando suporte do host")+" · ativos "+live+" · reservados "+locked+" · ofertas "+offers+" · pedidos "+requests+
            " · coletas "+receipts+" · incertos "+uncertain+" · inválidos "+invalid;}
}
