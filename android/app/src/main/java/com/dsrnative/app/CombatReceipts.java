package com.dsrnative.app;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Observed host HP reductions, not damage commands or enemy identity. */
final class CombatReceipts {
    static final int VERSION=1;
    private static final int WORDS=7,LIMIT=32;
    private long nextSend;
    private int lastSeen, received, ownReceived, lastDamage, offered;
    private String hostLink;
    void reset(){nextSend=0;lastSeen=received=ownReceived=lastDamage=offered=0;hostLink=null;}
    JSONObject outgoing(String room,int map,long now,int[] raw,String[] ids,int[] generations)throws JSONException{
        if(now<nextSend)return null;
        nextSend=now+250;
        if(raw==null||raw.length%WORDS!=0||raw.length>LIMIT*WORDS)return null;
        JSONArray rows=new JSONArray();
        for(int i=0;i<raw.length;i+=WORDS){
            int seq=raw[i],slot=raw[i+2],gen=raw[i+3],before=raw[i+4],after=raw[i+5],age=raw[i+6];
            if(seq<=0||raw[i+1]!=map||slot<0||slot>=ids.length||slot>=generations.length||
                ids[slot]==null||gen!=generations[slot]||!valid(before,after,age))continue;
            rows.put(new JSONObject().put("seq",seq).put("player",ids[slot])
                .put("before",before).put("after",after).put("age",age));
            offered=Math.max(offered,seq);
        }
        if(rows.length()==0)return null;
        return new JSONObject().put("hcv",VERSION).put("room",room).put("map",map).put("hits",rows);
    }
    private static boolean valid(int before,int after,int age){
        return before>0&&before<=10000000&&after>=0&&after<before&&age>=0&&age<=3000;
    }
    void accept(String room,String link,int map,String self,JSONObject in)throws JSONException{
        if(!room.equals(in.optString("room"))||map<=0||map!=in.optInt("map"))return;
        JSONArray rows=in.optJSONArray("hits");
        if(rows==null||rows.length()>LIMIT)return;
        if(!link.equals(hostLink)){hostLink=link;lastSeen=0;}
        for(int i=0;i<rows.length();i++){
            JSONObject row=rows.optJSONObject(i);if(row==null)continue;
            int seq=row.optInt("seq",0),before=row.optInt("before",-1),after=row.optInt("after",-1),age=row.optInt("age",-1);
            String player=row.optString("player","");
            if(seq<=lastSeen||player.isEmpty()||player.length()>256||!valid(before,after,age))continue;
            lastSeen=seq;received++;if(self.equals(player))ownReceived++;
            lastDamage=before-after;
        }
    }
    String report(boolean host){
        return host?"\nCombat · último recibo host "+offered:
            "\nCombat · recibos host "+received+" · próprios "+ownReceived+" · último dano confirmado "+lastDamage;
    }
}
