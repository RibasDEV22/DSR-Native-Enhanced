package com.dsrnative.app;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import java.util.function.Consumer;

/** In-memory, connection-scoped authorization. No password or authorization is persisted. */
final class DeveloperModeManager {
    private final Handler main=new Handler(Looper.getMainLooper());
    private long expires;
    private int request;
    private Consumer<Boolean> pending;
    private Runnable revoked;
    private final Runnable timeout=this::lock;
    private final Runnable requestTimeout=()->{ Consumer<Boolean> cb=pending; pending=null; request=0; if(cb!=null)cb.accept(false); };
    void onRevoked(Runnable callback){revoked=callback;}
    boolean active(){return expires>SystemClock.elapsedRealtime();}
    boolean begin(Consumer<Boolean> callback){
        if(pending!=null || active())return false;
        pending=callback;main.postDelayed(requestTimeout,10000);return true;
    }
    void setRequest(int value){request=value;}
    void response(int req,boolean authorized,int ttl){
        if(req==0||req!=request)return;
        request=0;
        Consumer<Boolean> cb=pending;
        pending=null;main.removeCallbacks(requestTimeout);
        if(!authorized){lock();if(cb!=null)cb.accept(false);return;}
        if(cb==null)return;
        int seconds=Math.max(0,Math.min(3600,ttl));
        expires=SystemClock.elapsedRealtime()+seconds*1000L;
        main.removeCallbacks(timeout);main.postDelayed(timeout,seconds*1000L);
        cb.accept(seconds>0);
    }
    void lock(){
        boolean was=expires!=0;expires=0;request=0;
        Consumer<Boolean> cb=pending;pending=null;
        main.removeCallbacks(timeout);main.removeCallbacks(requestTimeout);
        if(was&&revoked!=null)revoked.run();
        if(cb!=null)cb.accept(false);
    }
}
