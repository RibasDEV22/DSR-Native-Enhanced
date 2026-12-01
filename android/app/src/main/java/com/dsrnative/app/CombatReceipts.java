package com.dsrnative.app;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import java.util.HashMap;
import java.util.Map;
import java.util.UUID;

/** Best-effort diagnostic receipts; never applies HP or identifies a remote NPC. */
final class CombatReceipts {
    static final int VERSION=2;
    private static final int WORDS=7,LIMIT=32,BATCH=8;
    private static final long RETRY_MS=650;
    private static final class Delivery {
        int ack,offered;long retryAt;
    }
    private final Map<String,Delivery> deliveries=new java.util.LinkedHashMap<>();
    private long nextPoll;
    private int lastSeen,received,ownReceived,lastDamage,offered;
    private String room,epoch,hostEpoch,hostId;
    void enter(String id){
        if(id.equals(room))return;
        room=id;epoch=UUID.randomUUID().toString();hostEpoch=hostId=null;
        lastSeen=received=ownReceived=lastDamage=offered=0;
        deliveries.clear();nextPoll=0;
    }
    // Preserve deduplication and acknowledgements across a transport reconnect
    // or a foreground pause in the same room.
    void suspend(){nextPoll=0;}
    boolean due(long now){
        if(now<nextPoll)return false;
        nextPoll=now+250;return true;
    }
    Map<String,JSONObject> outgoing(String room,int map,long now,int[] raw,String[] ids,
                                   int[] generations,Map<String,String> targets)throws JSONException{
        Map<String,JSONObject> out=new HashMap<>();
        if(!room.equals(this.room)||raw==null||raw.length%WORDS!=0||raw.length>LIMIT*WORDS)return out;
        for(String recipient:targets.keySet()){
            if(!deliveries.containsKey(recipient)&&deliveries.size()>=64)
                deliveries.remove(deliveries.keySet().iterator().next());
            Delivery d=deliveries.computeIfAbsent(recipient,k->new Delivery());
            if(now<d.retryAt)continue;
            JSONArray rows=new JSONArray();int high=d.ack;
            for(int i=0;i<raw.length&&rows.length()<BATCH;i+=WORDS){
                int seq=raw[i],slot=raw[i+2],gen=raw[i+3],before=raw[i+4],after=raw[i+5],age=raw[i+6];
                if(seq<=high||raw[i+1]!=map||slot<0||slot>=ids.length||slot>=generations.length||
                    ids[slot]==null||gen!=generations[slot]||!valid(before,after,age))continue;
                rows.put(new JSONObject().put("seq",seq).put("player",ids[slot])
                    .put("before",before).put("after",after).put("age",age));
                high=seq;
            }
            if(rows.length()==0)continue;
            d.offered=Math.max(d.offered,high);offered=Math.max(offered,high);
            d.retryAt=now+RETRY_MS;
            out.put(recipient,new JSONObject().put("hcv",VERSION).put("kind","hits")
                .put("room",room).put("epoch",epoch).put("map",map).put("hits",rows));
        }
        return out;
    }
    void acknowledge(String sender,JSONObject in){
        if(!"ack".equals(in.optString("kind"))||!epoch.equals(in.optString("epoch")))return;
        Delivery d=deliveries.get(sender);int seq=in.optInt("seq",0);
        if(d!=null&&CombatReceiptPolicy.acknowledge(d.ack,d.offered,seq)){d.ack=seq;d.retryAt=0;}
    }
    private static boolean valid(int before,int after,int age){
        return CombatReceiptPolicy.valid(before,after,age);
    }
    JSONObject accept(String room,String sender,int map,String self,JSONObject in)throws JSONException{
        if(!room.equals(this.room)||!"hits".equals(in.optString("kind"))||map<=0||map!=in.optInt("map"))return null;
        String incomingEpoch=in.optString("epoch","");
        if(incomingEpoch.length()!=36)return null;
        JSONArray rows=in.optJSONArray("hits");
        if(rows==null||rows.length()==0||rows.length()>BATCH)return null;
        if(!sender.equals(hostId)||!incomingEpoch.equals(hostEpoch)){
            hostId=sender;hostEpoch=incomingEpoch;lastSeen=0;
        }
        int high=0;
        for(int i=0;i<rows.length();i++){
            JSONObject row=rows.optJSONObject(i);if(row==null)continue;
            int seq=row.optInt("seq",0),before=row.optInt("before",-1),after=row.optInt("after",-1),age=row.optInt("age",-1);
            String player=row.optString("player","");
            if(seq<=0||player.isEmpty()||player.length()>256||!valid(before,after,age))continue;
            high=Math.max(high,seq);
            if(!CombatReceiptPolicy.newReceipt(lastSeen,seq))continue;
            lastSeen=seq;received++;if(self.equals(player))ownReceived++;
            lastDamage=before-after;
        }
        return high==0?null:new JSONObject().put("hcv",VERSION).put("kind","ack")
            .put("room",room).put("epoch",hostEpoch).put("seq",high);
    }
    String report(boolean host){
        int acked=0;for(Delivery d:deliveries.values())if(d.ack>0)acked++;
        return host?"\nCombat · último recibo host "+offered+" · clientes com ACK "+acked:
            "\nCombat · recibos host "+received+" · próprios "+ownReceived+" · último dano confirmado "+lastDamage;
    }
}
