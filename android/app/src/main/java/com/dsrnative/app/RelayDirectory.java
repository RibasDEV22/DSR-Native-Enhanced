package com.dsrnative.app;

import android.os.Handler;
import android.os.SystemClock;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.TimeUnit;
import okhttp3.*;
import org.json.*;

/** Bounded, asynchronous regional probes. No periodic probes outside a room. */
final class RelayDirectory {
    private final Handler main;
    private final OkHttpClient http=new OkHttpClient.Builder().connectTimeout(4,TimeUnit.SECONDS)
        .callTimeout(5,TimeUnit.SECONDS).retryOnConnectionFailure(false).followRedirects(false).build();
    private JSONArray nodes=new JSONArray(), results=new JSONArray();
    private int generation;
    private boolean running;
    private long sampled;
    RelayDirectory(Handler main){this.main=main;}
    void reset(JSONArray list){
        generation++;running=false;sampled=0;results=new JSONArray();nodes=list==null?new JSONArray():list;
    }
    boolean available(){return nodes.length()>0;}
    JSONArray results(){return results;}
    boolean fresh(){return sampled>0&&SystemClock.elapsedRealtime()-sampled<30000;}
    private static final String[] DEFAULT_IDS={"virginia","ohio","oregon","frankfurt","singapore"};
    static String regionLabel(String value){
        String key=value.trim().replaceFirst("(?i)-Server$","").toLowerCase(java.util.Locale.ROOT);
        switch(key){
            case "virginia":return "Virginia - US";
            case "ohio":return "Ohio - US";
            case "oregon":return "Oregon - US";
            case "frankfurt":return "Frankfurt - DE";
            case "singapore":return "Singapore - SG";
            default:return value;
        }
    }
    private JSONObject row(String id){
        for(int j=0;j<results.length();j++){
            JSONObject r=results.optJSONObject(j),h=r==null?null:r.optJSONObject("health");
            if(h!=null&&id.equals(h.optString("node")))return r;
        }
        return null;
    }
    private String bestId(){
        String best="";double cost=Double.POSITIVE_INFINITY;
        if(!fresh())return best;
        for(int i=0;i<results.length();i++){
            JSONObject r=results.optJSONObject(i),h=r==null?null:r.optJSONObject("health");
            if(h==null)continue;
            double rtt=r.optDouble("rtt",Double.NaN),jitter=r.optDouble("jitter",Double.NaN),loss=r.optDouble("loss",Double.NaN);
            if(!Double.isFinite(rtt)||!Double.isFinite(jitter)||!Double.isFinite(loss))continue;
            double score=rtt+3*jitter+600*loss;
            if(score<cost){best=h.optString("node");cost=score;}
        }
        return best;
    }
    String best(){
        String id=bestId();return id.isEmpty()?"":regionLabel(id);
    }
    String display(){
        StringBuilder out=new StringBuilder();
        String best=bestId();
        int count=nodes.length()==0?DEFAULT_IDS.length:Math.min(nodes.length(),32);
        for(int i=0;i<count;i++){
            JSONObject n=nodes.optJSONObject(i);
            if(nodes.length()!=0&&n==null)continue;
            String id=n==null?DEFAULT_IDS[i]:n.optString("id");
            String name=n==null?regionLabel(id):regionLabel(n.optString("name",id));
            if(out.length()>0)out.append('\n');
            out.append(name).append(" · ");
            JSONObject r=row(id);
            if(r==null||!fresh())out.append(running?Strings.t("net_servers_testing"):"—");
            else {
                JSONObject h=r.optJSONObject("health");
                out.append(Math.round(r.optDouble("rtt"))).append(" ms · ±").append(Math.round(r.optDouble("jitter"))).append(" ms · ")
                    .append(h.optInt("sockets")).append('/').append(h.optInt("capacity"));
                if(id.equals(best))out.append(" · ").append(Strings.t("net_servers_best"));
            }
        }
        return out.toString();
    }
    void probe(java.util.function.Consumer<JSONArray> done){
        if(running||nodes.length()==0)return;
        running=true;int gen=generation;
        final JSONArray rows=new JSONArray();
        final int[] left={Math.min(nodes.length(),32)};
        int count=left[0];
        for(int i=0;i<count;i++){
            JSONObject n=nodes.optJSONObject(i);
            new Probe(gen,n,row->{
                if(gen!=generation)return;
                if(row!=null)rows.put(row);
                if(--left[0]==0){results=rows;sampled=SystemClock.elapsedRealtime();running=false;done.accept(rows);}
            }).next();
        }
    }
    private final class Probe {
        final int gen;final JSONObject node;final java.util.function.Consumer<JSONObject> done;
        final List<Long> times=new ArrayList<>();int attempts;JSONObject health;
        Probe(int gen,JSONObject node,java.util.function.Consumer<JSONObject> done){this.gen=gen;this.node=node;this.done=done;}
        void next(){
            if(gen!=generation)return;
            if(attempts==3){
                if(times.isEmpty()||health==null){done.accept(null);return;}
                Collections.sort(times);double median=times.get(times.size()/2),jitter=0;
                for(long t:times)jitter+=Math.abs(t-median);
                done.accept(MultiplayerClient.json("rtt",median,"jitter",jitter/times.size(),"loss",(3-times.size())/3.0,"health",health));
                return;
            }
            attempts++;
            String url=node==null?"":node.optString("url");
            if(!url.matches("https://[A-Za-z0-9.-]+(?::[0-9]+)?")){done.accept(null);return;}
            long begin=SystemClock.elapsedRealtime();
            http.newCall(new Request.Builder().url(url+"/v1/relay/health").build()).enqueue(new Callback(){
                @Override public void onFailure(Call call,java.io.IOException e){main.post(Probe.this::next);}
                @Override public void onResponse(Call call,Response response){
                    JSONObject sample=null;
                    try(Response r=response){
                        if(r.isSuccessful()&&r.body()!=null){
                            String body=r.body().string();
                            if(body.length()<4096){
                                JSONObject h=new JSONObject(body);
                                if(node.optString("id").equals(h.optString("node"))&&h.optString("signature").length()==43)sample=h;
                            }
                        }
                    }catch(Exception ignored){}
                    JSONObject result=sample;long elapsed=SystemClock.elapsedRealtime()-begin;
                    main.post(()->{if(gen!=generation)return;if(result!=null&&elapsed<=10000){health=result;times.add(elapsed);}next();});
                }
            });
        }
    }
}
