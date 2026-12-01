package com.dsrnative.app;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Read-only bootstrap handshake. Never reports gameplay ready or applies a remote write. */
final class WorldSync {
    static final int VERSION=1;
    private static final int WORDS=8;
    private int request;
    private long nextRequest, receivedAt;
    private int[] local, remote;
    private int[] hostPose;
    private String room;
    void reset(){room=null;local=null;remote=null;hostPose=null;nextRequest=0;receivedAt=0;}
    void enter(String id){if(!id.equals(room)){reset();room=id;}}
    static boolean valid(int[] p){
        return p!=null&&p.length==WORDS&&p[0]>0&&bit(p[1])&&p[2]>=0&&p[2]<=1048576
            &&p[3]>=0&&p[3]<=1048576&&(p[1]!=0||(p[2]==0&&p[3]==0))
            &&p[4]>=-1&&p[4]<=5&&p[5]>=-1&&p[5]<=1&&bit(p[6])&&bit(p[7]);
    }
    private static boolean bit(int x){return x==0||x==1;}
    void sample(int[] p){local=valid(p)?p.clone():null;}
    JSONObject request(long now)throws JSONException{
        if(room==null||now<nextRequest)return null;
        nextRequest=now+1500;
        if(request==Integer.MAX_VALUE)request=0;
        return new JSONObject().put("wsv",VERSION).put("room",room).put("kind","probe_request").put("request",++request);
    }
    JSONObject reply(JSONObject in,int[] pose)throws JSONException{
        if(room==null||!room.equals(in.optString("room"))||local==null||pose==null||pose.length<8||pose[0]!=local[0])return null;
        int id=in.optInt("request",0);if(id<=0)return null;
        JSONArray p=new JSONArray(),v=new JSONArray();
        for(int x:local)p.put(x);for(int i=4;i<8;i++)v.put(pose[i]);
        return new JSONObject().put("wsv",VERSION).put("room",room).put("kind","probe_snapshot")
            .put("request",id).put("probe",p).put("pose",v);
    }
    boolean accept(JSONObject in,long now)throws JSONException{
        if(room==null||!room.equals(in.optString("room"))||in.optInt("request",0)!=request||request<=0)return false;
        JSONArray p=in.getJSONArray("probe"),v=in.getJSONArray("pose");
        if(p.length()!=WORDS||v.length()!=4)return false;
        int[] data=new int[WORDS],pos=new int[4];
        for(int i=0;i<WORDS;i++)data[i]=p.getInt(i);
        for(int i=0;i<4;i++)pos[i]=v.getInt(i);
        if(!valid(data)||Math.abs((long)pos[0])>20000000||Math.abs((long)pos[1])>20000000
            ||Math.abs((long)pos[2])>20000000||Math.abs((long)pos[3])>6400)return false;
        remote=data;hostPose=pos;receivedAt=now;return true;
    }
    String report(long now,boolean host){
        String s="\nWorld III · diagnóstico somente leitura";
        if(local!=null)s+="\nLocal mapa "+local[0]+" · flags "+local[1]+" · bancos "+local[2]+"/"+local[3]
            +" B · reset candidato "+local[4]+" · fogueira "+local[5]+" · objetos "+local[6]+" · ObjAct "+local[7];
        if(remote!=null&&now-receivedAt<=4500)s+="\nHost mapa "+remote[0]+" · flags "+remote[1]+" · reset "+remote[4]
            +" · posição "+hostPose[0]/1000f+", "+hostPose[1]/1000f+", "+hostPose[2]/1000f+" · snapshot recebido (não aplicado)";
        else if(host)s+="\nSnapshot host: este dispositivo é a autoridade";
        else s+="\nSnapshot host aguardando / indisponível";
        return s;
    }
}
