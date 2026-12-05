package com.dsrnative.app;

import android.content.Context;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.net.wifi.WifiManager;
import java.net.InetAddress;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Optional DNS-SD discovery. UDP broadcast remains available on devices
 * that do not implement NSD or whose network filters multicast. */
final class LanServiceDiscovery implements java.io.Closeable {
    private static final String TYPE="_dsrm-lan._tcp.";
    private final NsdManager manager;
    private WifiManager.MulticastLock lock;
    private final Map<String,InetAddress> resolved=new LinkedHashMap<>();
    private final ArrayDeque<NsdServiceInfo> waiting=new ArrayDeque<>();
    private final java.util.Set<String> known=new java.util.HashSet<>();
    private NsdManager.DiscoveryListener discovery;
    private NsdManager.RegistrationListener registration;
    private boolean resolving,closed;
    LanServiceDiscovery(Context context,boolean host){
        Context app=context.getApplicationContext();
        manager=(NsdManager)app.getSystemService(Context.NSD_SERVICE);
        try{
            WifiManager wifi=(WifiManager)app.getSystemService(Context.WIFI_SERVICE);
            if(wifi!=null){lock=wifi.createMulticastLock("DSRM-LAN");lock.setReferenceCounted(false);lock.acquire();}
        }catch(RuntimeException ignored){}
        if(manager==null)return;
        try{if(host)register();else discover();}catch(RuntimeException ignored){}
    }
    private void register(){
        NsdServiceInfo info=new NsdServiceInfo();
        info.setServiceName("DSRM-"+java.util.UUID.randomUUID().toString().substring(0,8));
        info.setServiceType(TYPE);info.setPort(LanLobby.PORT);
        registration=new NsdManager.RegistrationListener(){
            public void onServiceRegistered(NsdServiceInfo s){}
            public void onRegistrationFailed(NsdServiceInfo s,int error){}
            public void onServiceUnregistered(NsdServiceInfo s){}
            public void onUnregistrationFailed(NsdServiceInfo s,int error){}
        };
        manager.registerService(info,NsdManager.PROTOCOL_DNS_SD,registration);
    }
    private void discover(){
        discovery=new NsdManager.DiscoveryListener(){
            public void onDiscoveryStarted(String type){}
            public void onDiscoveryStopped(String type){}
            public void onStartDiscoveryFailed(String type,int error){}
            public void onStopDiscoveryFailed(String type,int error){}
            public void onServiceFound(NsdServiceInfo info){found(info);}
            public void onServiceLost(NsdServiceInfo info){lost(info);}
        };
        manager.discoverServices(TYPE,NsdManager.PROTOCOL_DNS_SD,discovery);
    }
    private synchronized void found(NsdServiceInfo info){
        if(closed||info==null||!info.getServiceName().startsWith("DSRM-")||known.size()>=32)return;
        if(!known.add(info.getServiceName()))return;
        waiting.add(info);next();
    }
    private synchronized void lost(NsdServiceInfo info){
        if(info==null)return;String name=info.getServiceName();
        known.remove(name);resolved.remove(name);waiting.removeIf(s->name.equals(s.getServiceName()));
    }
    private synchronized void next(){
        if(closed||resolving||waiting.isEmpty())return;
        NsdServiceInfo service=waiting.removeFirst();resolving=true;
        try{
            manager.resolveService(service,new NsdManager.ResolveListener(){
                public void onResolveFailed(NsdServiceInfo info,int error){complete(service,null);}
                public void onServiceResolved(NsdServiceInfo info){complete(service,info);}
            });
        }catch(RuntimeException e){complete(service,null);}
    }
    private synchronized void complete(NsdServiceInfo requested,NsdServiceInfo info){
        resolving=false;if(closed)return;
        String name=requested.getServiceName();
        if(info!=null&&known.contains(name)&&info.getPort()==LanLobby.PORT&&info.getHost()!=null&&LanLobby.local(info.getHost()))
            resolved.put(name,info.getHost());
        else known.remove(name);
        next();
    }
    synchronized List<InetAddress> addresses(){return new ArrayList<>(resolved.values());}
    public synchronized void close(){
        if(closed)return;closed=true;waiting.clear();known.clear();resolved.clear();
        if(manager!=null){
            if(discovery!=null)try{manager.stopServiceDiscovery(discovery);}catch(RuntimeException ignored){}
            if(registration!=null)try{manager.unregisterService(registration);}catch(RuntimeException ignored){}
        }
        if(lock!=null)try{if(lock.isHeld())lock.release();}catch(RuntimeException ignored){}
    }
}
