package com.dsrnative.app;

import java.util.HashMap;
import java.util.Map;
import org.json.JSONException;
import org.json.JSONObject;

/** Host-authorized native reset requests; no raw flags, checkpoint or save writes. */
final class WorldReset {
    private String room;
    private final Map<String,Long> seen=new HashMap<>();
    private final Map<String,String> acknowledgedLinks=new HashMap<>();
    private long localNonce, pending, nextSend, expires, epoch, lastEpoch, broadcastUntil;
    private String origin="";
    private long originNonce;
    private int originMap,pendingMap;
    private int lastLocal=-1;
    private int[] status;
    void suspend(){lastLocal=-1;status=null;}
    // Never replay a rest queued before an invasion after the last invader leaves.
    void cancelPending(){
        pending=nextSend=expires=broadcastUntil=0;
        pendingMap=0;acknowledgedLinks.clear();
        lastLocal=-1;
    }
    void observeBlocked(int[] state){
        cancelPending();
        if(state!=null&&state.length>=5){status=state;lastLocal=state[0];}
    }
    void enter(String id){
        if(id.equals(room))return;
        room=id;seen.clear();acknowledgedLinks.clear();pending=nextSend=expires=epoch=lastEpoch=broadcastUntil=0;
        origin="";originNonce=0;originMap=pendingMap=0;lastLocal=-1;status=null;
    }
    private JSONObject packet(String kind)throws JSONException{
        return new JSONObject().put("wrv",1).put("room",room).put("kind",kind);
    }
    private void commit(String from,long nonce,int map,long now){
        epoch=Math.max(epoch+1,now+1);origin=from;originNonce=nonce;acknowledgedLinks.clear();
        originMap=map;
        broadcastUntil=now+8000;nextSend=0;
    }
    void observe(String self,boolean host,long now,int map,int[] state){
        if(state==null||state.length<5)return;
        status=state;
        if(lastLocal>=0&&state[0]>lastLocal){
            localNonce=Math.max(localNonce+1,now+1);
            if(host)commit(self,localNonce,map,now);
            else{pending=localNonce;pendingMap=map;expires=now+12000;nextSend=0;}
        }
        lastLocal=state[0];
    }
    JSONObject outgoing(boolean host,long now)throws JSONException{
        if(room==null||now<nextSend)return null;
        if(host){
            if(epoch==0||now>broadcastUntil)return null;
            nextSend=now+750;
            return packet("reset").put("epoch",epoch).put("origin",origin).put("nonce",originNonce).put("map",originMap);
        }
        if(pending==0||now>expires){pending=0;return null;}
        nextSend=now+750;
        return packet("request").put("nonce",pending).put("map",pendingMap);
    }
    // Sender role, room and authenticated P2P member are checked by caller.
    JSONObject request(String from,JSONObject p,int localMap,long now)throws JSONException{
        long nonce=p.optLong("nonce",0);if(nonce<=0)return null;
        int map=p.optInt("map",0);
        if(map<0)return null;
        if(map>0&&localMap==0)return null;
        if(map>0&&localMap!=map)return packet("ack").put("nonce",nonce);
        if(map==0)map=localMap;
        long old=seen.getOrDefault(from,0L);
        if(nonce<old)return null;
        if(nonce>old){
            // Prevent a peer from flooding native resets; retries remain idempotent.
            if(epoch>0&&now+1-epoch<1000)return null;
            seen.put(from,nonce);commit(from,nonce,map,now);
            SettingsMenu.nativeWorldReset(map);
        }
        return packet("ack").put("nonce",nonce);
    }
    Map<String,String> unacknowledged(Map<String,String> targets){
        Map<String,String> out=new HashMap<>(targets);
        out.entrySet().removeIf(e->e.getValue().equals(acknowledgedLinks.get(e.getKey())));
        return out;
    }
    void delivered(String sender,String link,JSONObject p){
        if(epoch>0&&p.optLong("epoch",0)==epoch)acknowledgedLinks.put(sender,link);
    }
    JSONObject accept(String self,JSONObject p)throws JSONException{
        String kind=p.optString("kind");
        if("ack".equals(kind)){
            if(p.optLong("nonce",0)==pending)pending=0;
            return null;
        }
        if(!"reset".equals(kind))return null;
        long e=p.optLong("epoch",0),n=p.optLong("nonce",0);
        int map=p.optInt("map",0);
        String from=p.optString("origin");
        if(e<lastEpoch||e<=0||n<=0||from.isEmpty()||map<0)return null;
        if(e>lastEpoch){
            lastEpoch=e;
            if(self.equals(from)){if(pending==n)pending=0;}
            else SettingsMenu.nativeWorldReset(map);
        }
        // Acknowledge receipt (not native completion). Duplicate packets re-ACK.
        return packet("delivered").put("epoch",e);
    }
    String report(){
        return "\nReset experimental · ciclo "+Math.max(epoch,lastEpoch)+" · pedido "+(pending!=0?"pendente":"—")+" · ACK de entrega "+acknowledgedLinks.size()
            +(status==null?" · sem leitura":" · locais "+status[0]+" · remotos "+status[1]+" · falhas "+status[2]+" · estágio "+status[3]+" · fila "+status[4])
            +(status!=null&&status.length>=12?"\nReset fases máscara "+Integer.toBinaryString(status[5])+" · bloqueio eventos "+status[6]+" · concluídos "+status[7]
                +"\nObjAct reconstruções "+status[8]+" · recusadas "+status[9]+" · resultado "+status[10]+" · entradas "+status[11]:"")
            +(status!=null&&status.length>=20?"\nProps físicos · carregados "+status[12]+" · elegíveis "+status[13]+" · observados íntegros "+status[14]
                +"\nRestauração física · pedidos "+status[15]+" · HP/flag verificados "+status[16]+" · recusados "+status[17]+" · resultado "+status[18]+" · fila "+status[19]:"")
            +(status!=null&&status.length>=27?"\nRecuperação jogador · concluídas "+status[20]+" · falhas "+status[21]+" · resultado "+status[22]
                +" · limite Estus "+status[23]+" · HP "+status[24]+" → "+status[25]+"/"+status[26]:"");
    }
}
