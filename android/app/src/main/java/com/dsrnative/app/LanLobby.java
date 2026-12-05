package com.dsrnative.app;

import org.json.JSONObject;
import org.json.JSONArray;
import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.*;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;
import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

/** Local-only signaling; gameplay still uses the existing WebRTC links.
 * No global server, STUN, TURN, account or public room advertisement is needed.
 * The signaling channel is not encrypted: use on trusted local networks. */
final class LanLobby {
    static final int PORT=47781, DISCOVERY=47782, MAX_FRAME=65536;
    private static final String MAGIC="DSRNE-LAN-1";
    static JSONObject json(Object... fields){return MultiplayerClient.json(fields);}
    static String token(){return UUID.randomUUID().toString();}
    static boolean country(String code){return Arrays.asList(Locale.getISOCountries()).contains(code);}
    static String proof(String room,String password,String challenge){
        try{
            byte[] key=MessageDigest.getInstance("SHA-256").digest((room+"\n"+password).getBytes(StandardCharsets.UTF_8));
            Mac mac=Mac.getInstance("HmacSHA256");mac.init(new SecretKeySpec(key,"HmacSHA256"));
            return android.util.Base64.encodeToString(mac.doFinal(challenge.getBytes(StandardCharsets.UTF_8)),android.util.Base64.NO_WRAP);
        }catch(Exception e){return "";}
    }
    static boolean local(InetAddress ip){
        if(ip.isAnyLocalAddress()||ip.isMulticastAddress())return false;
        if(ip.isLoopbackAddress()||ip.isSiteLocalAddress()||ip.isLinkLocalAddress())return true;
        byte[] b=ip.getAddress();
        if(b.length==4&&(b[0]&255)==100&&((b[1]&255)&192)==64)return true;
        if(b.length==16&&((b[0]&254)==252))return true;
        try{
            for(NetworkInterface ni:Collections.list(NetworkInterface.getNetworkInterfaces())){
                if(!ni.isUp())continue;
                for(InterfaceAddress entry:ni.getInterfaceAddresses()){
                    byte[] a=entry.getAddress().getAddress();int bits=entry.getNetworkPrefixLength();
                    if(a.length!=b.length||bits<=0||bits>a.length*8)continue;
                    boolean match=true;
                    for(int i=0;i<bits;i++)if(((a[i/8]^b[i/8])&(128>>(i%8)))!=0){match=false;break;}
                    if(match)return true;
                }
            }
        }catch(Exception ignored){}
        return false;
    }
    static InetAddress address(String text)throws IOException{
        String value=text.trim();
        if(!value.matches("[0-9.]+")&&!value.matches("[0-9A-Fa-f:]+(?:%[A-Za-z0-9_.-]+)?"))throw new IOException("numeric IP required");
        InetAddress ip=InetAddress.getByName(value);
        if(!local(ip))throw new IOException("not a local address");
        return ip;
    }
    static String addresses(){
        ArrayList<String> list=new ArrayList<>();
        try{for(NetworkInterface ni:Collections.list(NetworkInterface.getNetworkInterfaces()))if(ni.isUp()&&!ni.isLoopback())
            for(InetAddress ip:Collections.list(ni.getInetAddresses()))if(ip instanceof Inet4Address&&!ip.isLoopbackAddress()&&!ip.isLinkLocalAddress())list.add(ip.getHostAddress());
        }catch(Exception ignored){}
        return String.join(" / ",list);
    }
    private static android.net.ConnectivityManager connectivity(android.content.Context context){
        return (android.net.ConnectivityManager)context.getSystemService(android.content.Context.CONNECTIVITY_SERVICE);
    }
    private static boolean localNetwork(android.net.ConnectivityManager cm,android.net.Network network){
        android.net.NetworkCapabilities caps=cm.getNetworkCapabilities(network);
        return caps!=null&&(caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_WIFI)||
            caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_BLUETOOTH)||
            caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_ETHERNET));
    }
    private static List<InetAddress> gateways(android.content.Context context){
        List<InetAddress> targets=new ArrayList<>();
        try{
            android.net.ConnectivityManager cm=connectivity(context);
            if(cm==null)return targets;
            for(android.net.Network network:cm.getAllNetworks()){
                if(!localNetwork(cm,network))continue;
                android.net.LinkProperties lp=cm.getLinkProperties(network);if(lp==null)continue;
                for(android.net.RouteInfo route:lp.getRoutes()){
                    InetAddress gateway=route.getGateway();
                    if(gateway!=null&&local(gateway)&&!gateway.isLoopbackAddress()&&!targets.contains(gateway))targets.add(gateway);
                }
            }
        }catch(RuntimeException ignored){}
        return targets;
    }
    private static android.net.Network matchingNetwork(android.content.Context context,InetAddress target){
        try{
            android.net.ConnectivityManager cm=connectivity(context);if(cm==null)return null;
            for(android.net.Network network:cm.getAllNetworks()){
                if(!localNetwork(cm,network))continue;
                android.net.LinkProperties lp=cm.getLinkProperties(network);if(lp==null)continue;
                for(android.net.LinkAddress address:lp.getLinkAddresses()){
                    byte[] a=address.getAddress().getAddress(),b=target.getAddress();int bits=address.getPrefixLength();
                    if(a.length!=b.length||bits<=0||bits>a.length*8)continue;
                    boolean match=true;
                    for(int i=0;i<bits;i++)if(((a[i/8]^b[i/8])&(128>>(i%8)))!=0){match=false;break;}
                    if(match)return network;
                }
            }
        }catch(RuntimeException ignored){}
        return null;
    }
    private static Socket openLocal(android.content.Context context,InetAddress target,int timeout)throws IOException{
        android.net.Network network=target.isLoopbackAddress()?null:matchingNetwork(context,target);
        Socket socket=new Socket();
        try{
            if(network!=null)try{network.bindSocket(socket);}catch(IOException|RuntimeException ignored){}
            socket.connect(new InetSocketAddress(target,PORT),timeout);
            return socket;
        }catch(IOException e){try{socket.close();}catch(IOException ignored){}throw e;}
    }
    private static String read(DataInputStream in)throws IOException{
        int n=in.readInt();if(n<=0||n>MAX_FRAME)throw new IOException("frame size");
        byte[] bytes=new byte[n];in.readFully(bytes);return new String(bytes,StandardCharsets.UTF_8);
    }
    private static void write(DataOutputStream out,String value)throws IOException{
        byte[] bytes=value.getBytes(StandardCharsets.UTF_8);
        if(bytes.length==0||bytes.length>MAX_FRAME)throw new IOException("frame size");
        out.writeInt(bytes.length);out.write(bytes);out.flush();
    }
    static final class Wire implements Closeable{
        private final Socket socket;
        private final DataInputStream in;
        private final DataOutputStream out;
        private final ArrayBlockingQueue<String> pending=new ArrayBlockingQueue<>(64);
        private final AtomicBoolean closed=new AtomicBoolean();
        private final Runnable ended;
        Wire(Socket socket,Runnable ended)throws IOException{
            this.socket=socket;this.ended=ended;
            socket.setTcpNoDelay(true);socket.setSoTimeout(45000);
            in=new DataInputStream(new BufferedInputStream(socket.getInputStream()));
            out=new DataOutputStream(new BufferedOutputStream(socket.getOutputStream()));
        }
        void start(Consumer<String> receive){
            new Thread(()->{try{while(!closed.get())receive.accept(read(in));}catch(Exception ignored){}finally{close();}},"DSR-LAN-read").start();
            new Thread(()->{try{while(!closed.get()){String value=pending.take();if(value.isEmpty())break;write(out,value);}}catch(Exception ignored){}finally{close();}},"DSR-LAN-write").start();
        }
        boolean send(String value){return !closed.get()&&value.length()<=MAX_FRAME&&pending.offer(value);}
        public void close(){
            if(!closed.compareAndSet(false,true))return;
            pending.clear();pending.offer("");try{socket.close();}catch(IOException ignored){}
            ended.run();
        }
    }
    static void connect(android.content.Context context,String host,Consumer<Wire> connected,Consumer<String> receive,Runnable ended){
        new Thread(()->{
            Socket s=null;
            try{
                s=openLocal(context,address(host),4000);
                Wire w=new Wire(s,ended);connected.accept(w);w.start(receive);
            }catch(Exception e){if(s!=null)try{s.close();}catch(IOException ignored){}ended.run();}
        },"DSR-LAN-connect").start();
    }
    static final class Scanner implements Closeable{
        private volatile boolean closed;
        private volatile String manual="";
        private final LanServiceDiscovery nsd;
        private final android.content.Context context;
        private final Set<DatagramSocket> current=Collections.synchronizedSet(new HashSet<>());
        private final Map<String,JSONObject> cache=new LinkedHashMap<>();
        private final Map<String,Long> seen=new HashMap<>();
        Scanner(android.content.Context context,Consumer<List<JSONObject>> report){
            this.context=context.getApplicationContext();
            nsd=new LanServiceDiscovery(context,false);
            new Thread(()->{
                while(!closed){
                    Map<String,JSONObject> found=new LinkedHashMap<>();
                    scanBroadcast(found);
                    LinkedHashSet<InetAddress> targets=new LinkedHashSet<>();
                    String ip=manual;
                    if(!ip.isEmpty())try{targets.add(address(ip));}catch(Exception ignored){}
                    // DNS-SD supplies the actual peer address, including on networks
                    // that do not forward IPv4 broadcasts. Never sweep subnets.
                    targets.addAll(nsd.addresses());
                    targets.addAll(gateways(context));
                    int attempts=0;
                    for(InetAddress target:targets){
                        if(closed||attempts++>=8)break;
                        if(!local(target))continue;
                        try(Socket socket=openLocal(context,target,350)){
                            socket.setSoTimeout(350);
                            write(new DataOutputStream(socket.getOutputStream()),json("type","probe","magic",MAGIC).toString());
                            add(found,new JSONObject(read(new DataInputStream(socket.getInputStream()))),target);
                        }catch(Exception ignored){}
                    }
                    long now=android.os.SystemClock.elapsedRealtime();
                    for(Map.Entry<String,JSONObject> entry:found.entrySet()){
                        if(cache.size()<64||cache.containsKey(entry.getKey())){
                            cache.put(entry.getKey(),entry.getValue());seen.put(entry.getKey(),now);
                        }
                    }
                    seen.entrySet().removeIf(e->{if(now-e.getValue()>7500){cache.remove(e.getKey());return true;}return false;});
                    if(!closed)report.accept(new ArrayList<>(cache.values()));
                    try{Thread.sleep(1500);}catch(InterruptedException ignored){}
                }
            },"DSR-LAN-discovery").start();
        }
        private void scanBroadcast(Map<String,JSONObject> found){
            byte[] query=MAGIC.getBytes(StandardCharsets.UTF_8);
            ArrayList<DatagramSocket> sockets=new ArrayList<>();
            try{
                DatagramSocket fallback=new DatagramSocket();
                sockets.add(fallback);current.add(fallback);fallback.setBroadcast(true);fallback.setSoTimeout(30);
                sendQuery(fallback,query,InetAddress.getByName("255.255.255.255"));
                for(NetworkInterface ni:Collections.list(NetworkInterface.getNetworkInterfaces())){
                    if(!ni.isUp()||ni.isLoopback())continue;
                    for(InterfaceAddress a:ni.getInterfaceAddresses()){
                        InetAddress source=a.getAddress(),destination=a.getBroadcast();
                        if(!(source instanceof Inet4Address)||!local(source)||destination==null||sockets.size()>=12)continue;
                        try{
                            DatagramSocket ds=new DatagramSocket(new InetSocketAddress(source,0));
                            sockets.add(ds);current.add(ds);ds.setBroadcast(true);ds.setSoTimeout(30);
                            android.net.Network network=matchingNetwork(context,source);
                            if(network!=null)try{network.bindSocket(ds);}catch(IOException|RuntimeException ignored){}
                            sendQuery(ds,query,destination);
                            sendQuery(fallback,query,destination);
                        }catch(IOException ignored){}
                    }
                }
                long end=System.nanoTime()+850000000L;
                byte[] data=new byte[4096];
                while(!closed&&System.nanoTime()<end)for(DatagramSocket ds:sockets){
                    if(closed||System.nanoTime()>=end)break;
                    try{
                        DatagramPacket packet=new DatagramPacket(data,data.length);ds.receive(packet);
                        if(local(packet.getAddress()))add(found,new JSONObject(new String(data,0,packet.getLength(),StandardCharsets.UTF_8)),packet.getAddress());
                    }catch(Exception ignored){}
                }
            }catch(Exception ignored){}finally{
                for(DatagramSocket ds:sockets){ds.close();current.remove(ds);}
            }
        }
        private static void sendQuery(DatagramSocket ds,byte[] query,InetAddress target){
            try{ds.send(new DatagramPacket(query,query.length,target,DISCOVERY));}catch(IOException ignored){}
        }
        void manual(String ip){manual=ip.trim();}
        private static void add(Map<String,JSONObject> found,JSONObject packet,InetAddress address)throws Exception{
            if(!MAGIC.equals(packet.optString("magic")))return;
            JSONObject room=packet.optJSONObject("room");if(room==null||!"lan".equals(room.optString("transport")))return;
            String id=room.optString("id"),name=room.optString("name");
            int count=room.optInt("count"),limit=room.optInt("limit");
            if(id.length()>80||id.isEmpty()||name.isEmpty()||name.length()>48||count<1||limit<2||limit>6||count>limit)return;
            if(found.size()>=64&&!found.containsKey(id))return;
            room.put("lanAddress",address.getHostAddress());
            // Retain the first response on a cycle: duplicate discovery via
            // several interfaces must not duplicate the same room.
            found.putIfAbsent(id,room);
        }
        public void close(){
            closed=true;nsd.close();
            synchronized(current){for(DatagramSocket ds:current)ds.close();}
        }
    }
    static final class Server implements Closeable{
        final String ownerToken=token();
        private final ServerSocket tcp;
        private final DatagramSocket udp;
        private final LanServiceDiscovery nsd;
        private final Set<Peer> connections=new HashSet<>();
        private final Map<String,Peer> members=new LinkedHashMap<>();
        private final Map<String,String> gameplayLinks=new HashMap<>(),chatLinks=new HashMap<>();
        private boolean closed;
        private Peer owner;
        private String roomId,name,password,country,difficulty;
        private int limit;
        Server(android.content.Context context)throws IOException{
            tcp=new ServerSocket();DatagramSocket d=null;
            try{
                tcp.setReuseAddress(true);tcp.bind(new InetSocketAddress(PORT));
                d=new DatagramSocket(null);d.setReuseAddress(false);d.bind(new InetSocketAddress(DISCOVERY));udp=d;
            }catch(IOException e){try{tcp.close();}catch(IOException ignored){}if(d!=null)d.close();throw e;}
            nsd=new LanServiceDiscovery(context,true);
            new Thread(this::acceptLoop,"DSR-LAN-listen").start();
            new Thread(this::discoverLoop,"DSR-LAN-advertise").start();
        }
        private void acceptLoop(){
            while(!tcp.isClosed())try{
                Socket s=tcp.accept();
                synchronized(this){
                    if(closed||connections.size()>=12||!local(s.getInetAddress())){s.close();continue;}
                    Peer p=new Peer(s);connections.add(p);p.wire.start(text->receive(p,text));
                }
            }catch(IOException ignored){}
        }
        private void discoverLoop(){
            while(!udp.isClosed())try{
                byte[] bytes=new byte[128];DatagramPacket query=new DatagramPacket(bytes,bytes.length);udp.receive(query);
                if(!local(query.getAddress())||!MAGIC.equals(new String(bytes,0,query.getLength(),StandardCharsets.UTF_8)))continue;
                JSONObject packet; synchronized(this){packet=advertisement();}
                if(packet!=null){byte[] data=packet.toString().getBytes(StandardCharsets.UTF_8);udp.send(new DatagramPacket(data,data.length,query.getAddress(),query.getPort()));}
            }catch(IOException ignored){}
        }
        private final class Peer{
            final String id=token(),challenge=token();
            final boolean loopback;
            final Wire wire;
            boolean hello,host;
            JSONObject character;
            double tokens=80;long tokenAt=System.nanoTime();
            Peer(Socket s)throws IOException{loopback=s.getInetAddress().isLoopbackAddress();wire=new Wire(s,()->remove(this));}
            boolean rate(){long now=System.nanoTime();tokens=Math.min(80,tokens+(now-tokenAt)/1e9*40);tokenAt=now;if(tokens<1)return false;tokens--;return true;}
            void send(JSONObject value){if(!wire.send(value.toString()))wire.close();}
        }
        private JSONObject room(){
            return json("id",roomId,"name",name,"difficulty",difficulty,"country",country,"transport","lan",
                "count",members.size(),"limit",limit,"allowInvasion",false,"invasionOpen",false);
        }
        private JSONObject advertisement(){return roomId==null?null:json("magic",MAGIC,"room",room());}
        private static String pair(Peer a,Peer b){return a.id.compareTo(b.id)<0?a.id+":"+b.id:b.id+":"+a.id;}
        private String link(Map<String,String> map,Peer a,Peer b){return map.computeIfAbsent(pair(a,b),k->token());}
        private void session(Peer p){
            if(!members.containsKey(p.id)){p.send(json("type","session","room",JSONObject.NULL));return;}
            JSONArray roster=new JSONArray(),chat=new JSONArray();
            for(Peer other:members.values()){
                String game=other!=p&&(p.host||other.host)?link(gameplayLinks,p,other):"";
                roster.put(json("id",other.id,"role",other.host?"host":"ally","online",true,"character",other.character,"link",game,"transport","lan","trickleIce",true));
                if(other!=p)chat.put(json("id",other.id,"link",link(chatLinks,p,other),"offerer",p.id.compareTo(other.id)<0,"trickleIce",true));
            }
            p.send(json("type","session","room",room(),"members",roster,"ice",new JSONArray(),"communication",json("channel","world","links",chat),"invasionRound",JSONObject.NULL));
        }
        private void publish(){for(Peer p:new ArrayList<>(members.values()))session(p);}
        private void ack(Peer p,JSONObject request,String error){
            p.send(error==null?json("type","ok","req",request.optInt("req")):json("type","error","req",request.optInt("req"),"code",error));
        }
        private static boolean validText(String value,int max){
            if(value.isEmpty()||value.length()>max||value.trim().isEmpty())return false;
            for(int i=0;i<value.length();){int c=value.codePointAt(i);int type=Character.getType(c);if(type==Character.CONTROL||type==Character.FORMAT||type==Character.SURROGATE)return false;i+=Character.charCount(c);}
            return true;
        }
        private static boolean validCharacter(JSONObject c){return c!=null&&validText(c.optString("name"),64)&&c.optInt("level")>=1&&c.optInt("level")<=999;}
        private synchronized void receive(Peer p,String raw){
            if(closed||!connections.contains(p)||!p.rate())return;
            try{
                JSONObject m=new JSONObject(raw);String type=m.optString("type");
                if(!p.hello){
                    if("probe".equals(type)&&MAGIC.equals(m.optString("magic"))){JSONObject a=advertisement();if(a!=null)p.send(a);return;}
                    if(!"hello".equals(type)||m.optInt("v")!=1){p.wire.close();return;}
                    p.hello=true;p.send(json("type","welcome","v",1,"id",p.id,"resume",p.id,"resumed",false,"communication",1,"challenge",p.challenge));session(p);return;
                }
                switch(type){
                    case "create":{
                        JSONObject c=m.optJSONObject("character");String n=m.optString("name"),pw=m.optString("password"),dif=m.optString("difficulty"),co=m.optString("country");
                        int lim=m.optInt("limit");
                        if(!p.loopback||!ownerToken.equals(m.optString("lanOwner"))||roomId!=null||!validCharacter(c)||!validText(n,48)||!validText(pw,64)||pw.length()<4||lim<2||lim>6||
                           !Arrays.asList("normal","hard","very_hard").contains(dif)||(!co.isEmpty()&&!country(co))){ack(p,m,"invalid_fields");break;}
                        owner=p;p.host=true;p.character=c;roomId=token();name=n;password=pw;country=co;difficulty=dif;limit=lim;
                        members.put(p.id,p);ack(p,m,null);publish();break;
                    }
                    case "join":{
                        JSONObject c=m.optJSONObject("character");
                        if(roomId==null||!roomId.equals(m.optString("room"))||members.containsKey(p.id)||!validCharacter(c)||!"ally".equals(m.optString("role"))){ack(p,m,"invalid");break;}
                        if(members.size()>=limit){ack(p,m,"room_full");break;}
                        String expected=proof(roomId,password,p.challenge),provided=m.optString("proof");
                        if(expected.isEmpty()||!MessageDigest.isEqual(expected.getBytes(StandardCharsets.UTF_8),provided.getBytes(StandardCharsets.UTF_8))){ack(p,m,"password");break;}
                        p.character=c;members.put(p.id,p);ack(p,m,null);publish();break;
                    }
                    case "leave":ack(p,m,null);leave(p);session(p);break;
                    case "signal":case "comm_signal":case "retry":case "comm_retry":{
                        Peer target=members.get(m.optString("to"));boolean comm=type.startsWith("comm_");
                        Map<String,String> links=comm?chatLinks:gameplayLinks;
                        if(!members.containsKey(p.id)||target==null||target==p||(!comm&&!p.host&&!target.host)||!m.optString("link").equals(links.get(pair(p,target)))){ack(p,m,"invalid");break;}
                        if(type.endsWith("retry")){links.put(pair(p,target),token());ack(p,m,null);publish();break;}
                        String kind=m.optString("kind"),sdp=m.optString("sdp");
                        if(!Arrays.asList("offer","answer","ice").contains(kind)||sdp.isEmpty()||sdp.length()>60000){ack(p,m,"invalid");break;}
                        target.send(json("type",type,"from",p.id,"link",m.optString("link"),"kind",kind,"sdp",sdp));ack(p,m,null);break;
                    }
                    case "network_stats":{
                        if(!p.host||roomId==null){ack(p,m,"invalid");break;}
                        JSONArray rows=m.optJSONArray("peers");if(rows==null||rows.length()>5){ack(p,m,"invalid");break;}
                        JSONArray safe=new JSONArray();int sum=0;
                        for(int i=0;i<rows.length();i++){JSONObject row=rows.optJSONObject(i);if(row==null)continue;Peer other=members.get(row.optString("id"));int ping=row.optInt("ping",-1);
                            if(other!=null&&other!=p&&ping>=0&&ping<=10000&&row.optString("link").equals(gameplayLinks.get(pair(p,other)))){safe.put(json("id",other.id,"ping",ping,"route","direct"));sum+=ping;}}
                        for(Peer other:new ArrayList<>(members.values()))other.send(json("type","network_stats","room",roomId,"peers",safe,"ping",safe.length()==0?-1:sum/safe.length()));ack(p,m,null);break;
                    }
                    case "keepalive":case "comm_preferences":ack(p,m,null);break;
                    case "developer_unlock":case "developer_resume":case "developer_lock":
                        p.send(json("type","developer_state","req",m.optInt("req"),"authorized",false,"ttl",0));break;
                    default:ack(p,m,"invalid");
                }
            }catch(Exception e){p.wire.close();}
        }
        private void leave(Peer p){
            if(!members.containsKey(p.id))return;
            if(p==owner){
                ArrayList<Peer> all=new ArrayList<>(members.values());members.clear();roomId=null;password=null;owner=null;
                gameplayLinks.clear();chatLinks.clear();p.host=false;
                for(Peer other:all)if(other!=p)other.send(json("type","session","room",JSONObject.NULL,"reason","room_closed"));
            }else{
                members.remove(p.id);gameplayLinks.keySet().removeIf(k->k.contains(p.id));chatLinks.keySet().removeIf(k->k.contains(p.id));publish();
            }
        }
        private synchronized void remove(Peer p){connections.remove(p);leave(p);}
        public synchronized void close(){
            if(closed)return;closed=true;nsd.close();try{tcp.close();}catch(IOException ignored){}udp.close();
            for(Peer p:new ArrayList<>(connections))p.wire.close();connections.clear();members.clear();password=null;roomId=null;
        }
    }
}
