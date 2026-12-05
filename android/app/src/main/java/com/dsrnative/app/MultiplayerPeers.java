package com.dsrnative.app;

import android.content.Context;
import android.media.AudioAttributes;
import android.os.Handler;
import android.os.HandlerThread;
import org.webrtc.AudioSource;
import org.webrtc.AudioTrack;
import org.webrtc.DataChannel;
import org.webrtc.IceCandidate;
import org.webrtc.MediaConstraints;
import org.webrtc.MediaStream;
import org.webrtc.MediaStreamTrack;
import org.webrtc.PeerConnection;
import org.webrtc.PeerConnectionFactory;
import org.webrtc.RtpSender;
import org.webrtc.RtpTransceiver;
import org.webrtc.SdpObserver;
import org.webrtc.SessionDescription;
import org.webrtc.audio.JavaAudioDeviceModule;

import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

/** WebRTC data channels, with all native calls serialized off the UI/game threads. */
final class MultiplayerPeers {
    interface Events {
        void signal(String id, String link, String kind, String sdp);
        void state(String id, String link, State state);
        default void message(String id, String link, String text) {}
        default void voiceError(MultiplayerPeers source) {}
        default void diagnostic(String id,String link,String detail) {}
        default void relayRequest(String id,String link,String avoid,boolean renew) {}
        default void networkStats(String id,String link,int ping,String route) {}
    }

    enum State { CONNECTING, CONNECTED, INTERRUPTED, FAILED }

    private static final int MAX_PENDING_TEXT_BYTES = 16 * 1024;
    private static final byte VOICE_OFF = 0, VOICE_ON = 1;
    private final String label;
    private final byte[] hello;
    private static final long GATHER_MS = 20000, CONNECT_MS = 75000, INTERRUPTED_MS = 12000;

    private final Context context;
    private final Events events;
    private final boolean communication;
    private final Map<String, Peer> peers = new HashMap<>();
    private HandlerThread thread;
    private Handler worker;
    private PeerConnectionFactory factory;
    private AudioSource audioSource;
    private AudioTrack voiceTrack;
    private boolean voice;
    private static boolean initialized;
    private static final okhttp3.OkHttpClient RELAY_HTTP=new okhttp3.OkHttpClient.Builder().connectTimeout(12,java.util.concurrent.TimeUnit.SECONDS).pingInterval(20,java.util.concurrent.TimeUnit.SECONDS).build();

    MultiplayerPeers(Context context, Events events) {
        this(context, events, false);
    }

    MultiplayerPeers(Context context, Events events, boolean communication) {
        this.context = context.getApplicationContext();
        this.events = events;
        this.communication = communication;
        label = communication ? "dsr-communication-v1" : "dsr-foundation-v1";
        hello = label.getBytes(StandardCharsets.US_ASCII);
    }

    void open(String id, String link, boolean host, List<PeerConnection.IceServer> ice) {
        open(id,link,host,ice,false,"auto");
    }
    void open(String id, String link, boolean host, List<PeerConnection.IceServer> ice,boolean trickle) {
        open(id,link,host,ice,trickle,"auto");
    }
    void open(String id, String link, boolean host, List<PeerConnection.IceServer> ice,boolean trickle,String transport) {
        open(id,link,host,ice,trickle,transport,false);
    }
    void open(String id,String link,boolean host,List<PeerConnection.IceServer> ice,boolean trickle,String transport,boolean adaptive) {
        if (worker == null) {
            thread = new HandlerThread("DSR-P2P", android.os.Process.THREAD_PRIORITY_BACKGROUND);
            thread.start();
            worker = new Handler(thread.getLooper());
        }
        worker.post(() -> {
            remove(id);
            Peer peer = new Peer(worker, id, link, host, trickle);
            peers.put(id, peer);
            if(adaptive&&!communication){
                peer.adaptive=new AdaptiveTransport(worker,RELAY_HTTP,new AdaptiveTransport.Events(){
                    public boolean direct(byte[] frame){return peer.directFrame(frame);}
                    public void state(State state){events.state(id,link,state);}
                    public void message(String text){events.message(id,link,text);}
                    public void route(int ping,String route){events.networkStats(id,link,ping,route);}
                    public void request(String avoid,boolean renew){events.relayRequest(id,link,avoid,renew);}
                    public void startDirect(){startPeer(peer,ice,"p2p");}
                });
                peer.deferredIce=ice;
            }else startPeer(peer,ice,transport);
        });
    }
    void relayAssignment(String id,String link,org.json.JSONObject assignment){
        if(worker!=null)worker.post(()->{Peer p=peers.get(id);if(p!=null&&link.equals(p.link)&&p.adaptive!=null)p.adaptive.assign(assignment);});
    }
    private void startPeer(Peer peer,List<PeerConnection.IceServer> ice,String transport){
        if(peer.started||peer.closed)return;
        peer.started=true;
            try {
                if (factory == null) {
                    synchronized (MultiplayerPeers.class) {
                        if (!initialized) {
                            PeerConnectionFactory.initialize(PeerConnectionFactory.InitializationOptions
                                    .builder(context).createInitializationOptions());
                            initialized = true;
                        }
                    }
                    factory = createFactory();
                }
                peer.open(ice,transport);
            } catch (RuntimeException | LinkageError failure) {
                android.util.Log.w("DSRNative", "Unable to start Multiplayer WebRTC", failure);
                peer.fail();
            }
    }

    void signal(String id, String link, String kind, String sdp) {
        if (worker == null) return;
        worker.post(() -> {
            Peer peer = peers.get(id);
            if (peer != null && link.equals(peer.link) && !peer.closed) {
                if(!peer.started&&peer.adaptive!=null)startPeer(peer,peer.deferredIce,"p2p");
                peer.signal(kind,sdp);
            }
        });
    }

    void reject(String id,String link,String reason){
        if(worker!=null)worker.post(()->{Peer p=peers.get(id);if(p!=null&&link.equals(p.link))p.fail(reason);});
    }
    private static final class StateSend {
        final Map<String,String> recipients;final byte[] data;
        StateSend(Map<String,String> recipients,byte[] data){this.recipients=recipients;this.data=data;}
    }
    private final java.util.concurrent.atomic.AtomicReference<StateSend> latestState=new java.util.concurrent.atomic.AtomicReference<>();
    private final java.util.concurrent.atomic.AtomicBoolean stateQueued=new java.util.concurrent.atomic.AtomicBoolean();
    void sendState(Map<String,String> recipients,String value){
        Handler target=worker;
        if(communication||target==null||recipients.isEmpty())return;
        byte[] bytes=value.getBytes(StandardCharsets.UTF_8);if(bytes.length>8192)return;
        latestState.set(new StateSend(new HashMap<>(recipients),bytes));
        if(stateQueued.compareAndSet(false,true)){
            if(!target.post(this::drainState)){stateQueued.set(false);latestState.set(null);}
        }
    }
    private void drainState(){
        StateSend state=latestState.getAndSet(null);
        byte[] packed=null;boolean attempted=false;
        if(state!=null)for(Map.Entry<String,String> entry:state.recipients.entrySet()){
            Peer peer=peers.get(entry.getKey());
            if(peer!=null&&entry.getValue().equals(peer.link)){
                if(peer.adaptive!=null&&!attempted){attempted=true;packed=PosePacketCodec.pack(state.data);}
                peer.sendState(state.data,packed);
            }
        }
        stateQueued.set(false);
        Handler target=worker;
        if(latestState.get()!=null&&target!=null&&stateQueued.compareAndSet(false,true)){
            if(!target.post(this::drainState)){stateQueued.set(false);latestState.set(null);}
        }
    }
    // Diagnostic traffic never queues ahead of a pending state or a busy
    // channel. The receipt protocol retries with a bounded window.
    void sendCombat(String id,String link,String value){
        Handler target=worker;
        if(communication||target==null||id==null||link==null)return;
        byte[] bytes=value.getBytes(StandardCharsets.UTF_8);
        if(bytes.length>2048)return;
        target.post(()->{
            if(stateQueued.get()||latestState.get()!=null)return;
            Peer peer=peers.get(id);
            if(peer!=null&&link.equals(peer.link))peer.sendCombat(bytes);
        });
    }
    // Tagged world frames share SCTP but have independent receive tokens.
    // Keep a small buffer budget so gameplay poses are not starved.
    void sendWorld(String id,String link,String value,java.util.function.IntConsumer result){
        Handler target=worker;
        byte[] json=value.getBytes(StandardCharsets.UTF_8);
        if(communication||target==null||json.length>8192){result.accept(0);return;}
        byte[] bytes=new byte[json.length+4];bytes[0]='W';bytes[1]='R';bytes[2]='S';bytes[3]=(byte)WorldRegistrySync.VERSION;
        System.arraycopy(json,0,bytes,4,json.length);
        if(!target.post(()->{Peer peer=peers.get(id);result.accept(peer!=null&&link.equals(peer.link)&&peer.sendWorld(bytes)?1:0);}))result.accept(0);
    }
    void sendText(Map<String, String> recipients, String text, java.util.function.IntConsumer result) {
        byte[] bytes = text.getBytes(StandardCharsets.UTF_8);
        if (worker == null) { result.accept(0); return; }
        worker.post(() -> {
            int sent = 0;
            for (Map.Entry<String, String> recipient : recipients.entrySet()) {
                Peer peer = peers.get(recipient.getKey());
                if (peer != null && recipient.getValue().equals(peer.link) && peer.sendText(bytes)) sent++;
            }
            result.accept(sent);
        });
    }

    void setVoice(boolean enabled) {
        if (worker == null) return;
        worker.post(() -> {
            if (voice == enabled) return;
            voice = enabled;
            for (Peer peer : peers.values()) {
                peer.sendVoiceState();
                peer.updateVoice();
            }
        });
    }

    private PeerConnectionFactory createFactory() {
        PeerConnectionFactory.Builder builder = PeerConnectionFactory.builder();
        if (!communication) return builder.createPeerConnectionFactory();
        JavaAudioDeviceModule audio = JavaAudioDeviceModule.builder(context)
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build())
                .setAudioRecordErrorCallback(new JavaAudioDeviceModule.AudioRecordErrorCallback() {
                    @Override public void onWebRtcAudioRecordInitError(String error) { events.voiceError(MultiplayerPeers.this); }
                    @Override public void onWebRtcAudioRecordStartError(
                            JavaAudioDeviceModule.AudioRecordStartErrorCode code, String error) { events.voiceError(MultiplayerPeers.this); }
                    @Override public void onWebRtcAudioRecordError(String error) { events.voiceError(MultiplayerPeers.this); }
                }).createAudioDeviceModule();
        try {
            return builder.setAudioDeviceModule(audio).createPeerConnectionFactory();
        } finally {
            audio.release();
        }
    }

    private AudioTrack microphone() {
        if (voiceTrack == null) {
            MediaConstraints constraints = new MediaConstraints();
            constraints.optional.add(new MediaConstraints.KeyValuePair("googNoiseSuppression", "true"));
            audioSource = factory.createAudioSource(constraints);
            voiceTrack = factory.createAudioTrack("dsr-voice", audioSource);
        }
        return voiceTrack;
    }

    void close(String id) {
        if (worker != null) worker.post(() -> remove(id));
    }

    private void remove(String id) {
        Peer peer = peers.remove(id);
        if (peer != null) peer.dispose();
    }

    void shutdown() {
        if (worker == null) return;
        HandlerThread owner = thread;
        worker.post(() -> {
            for (Peer peer : peers.values()) peer.dispose();
            peers.clear();
            if (voiceTrack != null) voiceTrack.dispose();
            if (audioSource != null) audioSource.dispose();
            if (factory != null) factory.dispose();
            factory = null;
            owner.quitSafely();
        });
    }

    private final class Peer implements PeerConnection.Observer, DataChannel.Observer {
        final Handler handler;
        final String id, link;
        final boolean host, trickle;
        final java.util.ArrayList<IceCandidate> pendingLocalIce=new java.util.ArrayList<>(),pendingRemoteIce=new java.util.ArrayList<>();
        final java.util.HashSet<String> sentIce=new java.util.HashSet<>();
        boolean remoteReady;
        int trickled, remoteAccepted, remoteRejected, hostCandidates, srflxCandidates, relayCandidates;
        String transportMode="auto";
        AdaptiveTransport adaptive;
        List<PeerConnection.IceServer> deferredIce;
        boolean started;
        boolean directFrame(byte[] frame){return !closed&&state==State.CONNECTED&&channel!=null&&channel.bufferedAmount()<65536&&channel.send(new DataChannel.Buffer(ByteBuffer.wrap(frame),true));}
        final Runnable flushIce=this::flushLocalIce;
        final Runnable statsTick=this::pollStats;
        boolean statsPending;
        double smoothPing=-1;
        final Runnable gatherTimeout = this::sendLocalDescription;
        final Runnable timeout = () -> fail("timeout ICE/data channel");
        PeerConnection pc;
        DataChannel channel;
        RtpSender audioSender;
        boolean remoteVoice, audioEnabled;
        private final AtomicBoolean helloQueued = new AtomicBoolean();
        private final AtomicBoolean voiceQueued = new AtomicBoolean();
        private volatile boolean requestedVoice;
        private double textTokens = 6,worldTokens=12;
        private long lastWorld=android.os.SystemClock.elapsedRealtime();
        private synchronized boolean allowWorld(){
            long now=android.os.SystemClock.elapsedRealtime();
            worldTokens=Math.min(12,worldTokens+(now-lastWorld)/80.0);lastWorld=now;
            if(worldTokens<1)return false;worldTokens--;return true;
        }
        private long lastText = android.os.SystemClock.elapsedRealtime();
        State state = State.CONNECTING;
        boolean localDescriptionSet, localSent, remoteSet, sentHello, receivedHello, closed;

        Peer(Handler handler, String id, String link, boolean host,boolean trickle) {
            this.handler = handler;
            this.id = id;
            this.link = link;
            this.host = host;
            this.trickle=trickle;
        }

        void open(List<PeerConnection.IceServer> ice,String transport) {
            transportMode=transport;
            diagnostic("iniciando WebRTC · modo="+transport+" · servidores ICE="+ice.size()+" · trickle="+trickle);
            PeerConnection.RTCConfiguration config = new PeerConnection.RTCConfiguration(ice);
            config.sdpSemantics = PeerConnection.SdpSemantics.UNIFIED_PLAN;
            if ("relay".equals(transport)) config.iceTransportsType = PeerConnection.IceTransportsType.RELAY;
            if (communication) config.bundlePolicy = PeerConnection.BundlePolicy.MAXBUNDLE;
            pc = factory.createPeerConnection(config, this);
            if (pc == null) { fail(); return; }
            handler.postDelayed(timeout, CONNECT_MS);
            if (communication) {
                pc.setAudioRecording(false);
                pc.setAudioPlayout(false);
                if (host) {
                    RtpTransceiver audio = pc.addTransceiver(MediaStreamTrack.MediaType.MEDIA_TYPE_AUDIO);
                    if (audio == null) { fail(); return; }
                    audioSender = audio.getSender();
                }
            }
            if (host) {
                bind(pc.createDataChannel(label, new DataChannel.Init()));
                if (!closed) pc.createOffer(new Sdp(true, null), new MediaConstraints());
            }
        }

        void signal(String kind, String sdp) {
            if(pc==null||closed)return;
            if("ice".equals(kind)){if(trickle)receiveIce(sdp);return;}
            if (remoteSet || !(host ? "answer" : "offer").equals(kind)) return;
            remoteSet = true;
            diagnostic("SDP remoto recebido: "+kind);
            SessionDescription.Type type = host ? SessionDescription.Type.ANSWER : SessionDescription.Type.OFFER;
            pc.setRemoteDescription(new Sdp(false, () -> {
                remoteReady=true;
                for(IceCandidate candidate:pendingRemoteIce)addRemoteIce(candidate);
                pendingRemoteIce.clear();
                if (!host) answer();
            }), new SessionDescription(type, sdp));
        }

        void answer() {
            if (communication) {
                List<RtpTransceiver> transceivers = pc.getTransceivers();
                if (transceivers.size() != 1) { fail(); return; }
                RtpTransceiver audio = transceivers.get(0);
                if (audio.getMediaType() != MediaStreamTrack.MediaType.MEDIA_TYPE_AUDIO
                        || !audio.setDirection(RtpTransceiver.RtpTransceiverDirection.SEND_RECV)) {
                    fail();
                    return;
                }
                audioSender = audio.getSender();
            }
            pc.createAnswer(new Sdp(true, null), new MediaConstraints());
        }

        private final class Sdp implements SdpObserver {
            private final boolean create;
            private final Runnable completion;
            Sdp(boolean create, Runnable completion) {
                this.create = create;
                this.completion = completion;
            }
            @Override public void onCreateSuccess(SessionDescription sdp) {
                handler.post(() -> {
                    if (!closed && create) pc.setLocalDescription(new Sdp(false, () -> {
                        localDescriptionSet = true;
                        diagnostic("SDP local pronto · coletando ICE");
                        if (pc.iceGatheringState() == PeerConnection.IceGatheringState.COMPLETE)
                            sendLocalDescription();
                        else handler.postDelayed(gatherTimeout, trickle?500:GATHER_MS);
                    }), sdp);
                });
            }
            @Override public void onSetSuccess() {
                handler.post(() -> { if (!closed && completion != null) completion.run(); });
            }
            @Override public void onCreateFailure(String error) { handler.post(() -> fail("falha ao criar SDP")); }
            @Override public void onSetFailure(String error) { handler.post(() -> fail("falha ao aplicar SDP")); }
        }

        void sendLocalDescription() {
            if (closed || !localDescriptionSet || localSent) return;
            SessionDescription description = pc.getLocalDescription();
            if (description == null) { fail(); return; }
            int hostCount=0,srflx=0,relay=0;
            for(String line:description.description.split("\\r?\\n")){
                if(!line.startsWith("a=candidate:"))continue;
                if(line.contains(" typ host"))hostCount++;
                else if(line.contains(" typ srflx"))srflx++;
                else if(line.contains(" typ relay"))relay++;
            }
            diagnostic("SDP "+(host?"offer":"answer")+" · ICE host="+hostCount+" srflx="+srflx+" relay="+relay+" · "+pc.iceGatheringState());
            if(!trickle&&hostCount+srflx+relay==0){fail("nenhum candidato ICE utilizável");return;}
            handler.removeCallbacks(gatherTimeout);
            localSent = true;
            events.signal(id, link, host ? "offer" : "answer", description.description);
            if(trickle){
                String mid=null;
                for(String line:description.description.split("\\r?\\n")){
                    if(line.startsWith("m="))mid=null;
                    if(line.startsWith("a=mid:"))mid=line.substring(6);
                    if(mid!=null&&line.startsWith("a=candidate:"))sentIce.add(mid+":"+line.substring(2));
                }
                flushLocalIce();
            }
        }

        void flushLocalIce(){
            if(closed||!trickle||!localSent)return;
            handler.removeCallbacks(flushIce);
            org.json.JSONArray batch=new org.json.JSONArray();
            while(!pendingLocalIce.isEmpty()&&trickled<80&&batch.length()<10){
                IceCandidate c=pendingLocalIce.remove(0);
                if(c.sdpMid==null||!validMLine(c.sdpMLineIndex)||!sentIce.add(c.sdpMid+":"+c.sdp))continue;
                try {
                    org.json.JSONObject row=new org.json.JSONObject();
                    row.put("mid",c.sdpMid);row.put("line",c.sdpMLineIndex);row.put("sdp",c.sdp);
                    batch.put(row);trickled++;
                }catch(org.json.JSONException ignored){}
            }
            if(batch.length()>0)events.signal(id,link,"ice",batch.toString());
            if(!pendingLocalIce.isEmpty()&&trickled<80)handler.postDelayed(flushIce,400);
            else pendingLocalIce.clear();
        }
        void receiveIce(String value){
            try{
                org.json.JSONArray batch=new org.json.JSONArray(value);
                if(batch.length()>10)return;
                for(int i=0;i<batch.length();i++){
                    org.json.JSONObject row=batch.getJSONObject(i);
                    IceCandidate c=new IceCandidate(row.getString("mid"),row.getInt("line"),row.getString("sdp"));
                    if(!validMLine(c.sdpMLineIndex)||c.sdp.length()>1024||!c.sdp.startsWith("candidate:"))continue;
                    if(remoteReady)addRemoteIce(c);
                    else if(pendingRemoteIce.size()<80)pendingRemoteIce.add(c);
                }
            }catch(org.json.JSONException invalid){diagnostic("ICE remoto inválido");}
        }
        boolean validMLine(int line){return line==0 || (communication && line==1);}
        void addRemoteIce(IceCandidate c){
            if(pc.addIceCandidate(c))remoteAccepted++;
            else {remoteRejected++;diagnostic("candidato ICE remoto recusado · "+candidateSummary());}
        }
        String candidateSummary(){
            return "modo="+transportMode+" · host="+hostCandidates+" srflx="+srflxCandidates+" relay="+relayCandidates
                    +" · ICE remoto aceito="+remoteAccepted+" recusado="+remoteRejected;
        }
        void bind(DataChannel value) {
            if (value == null) { fail(); return; }
            if (closed || channel != null || !label.equals(value.label())) {
                value.close();
                value.dispose();
                return;
            }
            channel = value;
            channel.registerObserver(this);
            channelState();
        }

        void channelState() {
            if (closed || channel == null) return;
            switch (channel.state()) {
                case OPEN:
                    diagnostic("data channel aberto · handshake");
                    if (!sentHello) sentHello = channel.send(new DataChannel.Buffer(ByteBuffer.wrap(hello), true));
                    if (!sentHello) { fail(); return; }
                    checkHello();
                    break;
                case CLOSED: fail(); break;
                default: break;
            }
        }

        void checkHello() {
            if (!sentHello || !receivedHello) return;
            PeerConnection.IceConnectionState ice = pc.iceConnectionState();
            if (ice == PeerConnection.IceConnectionState.CONNECTED
                    || ice == PeerConnection.IceConnectionState.COMPLETED) {
                handler.removeCallbacks(timeout);
                diagnostic("ICE e handshake confirmados");
                setState(State.CONNECTED);
            }
        }

        void setState(State next) {
            if (state == next) return;
            state = next;
            handler.removeCallbacks(statsTick);
            if (next == State.CONNECTED && !communication) handler.post(statsTick);
            if(adaptive!=null)adaptive.directState(state);else events.state(id, link, state);
            if (communication && next != State.FAILED) {
                if (next == State.CONNECTED) sendVoiceState();
                updateVoice();
            }
        }

        boolean sendState(byte[] bytes,byte[] packed) {
            if(adaptive!=null)return packed!=null?adaptive.send(packed,false,true):adaptive.send(bytes,false);
            return !closed&&state==State.CONNECTED&&channel!=null&&channel.bufferedAmount()<4096
                &&channel.send(new DataChannel.Buffer(ByteBuffer.wrap(bytes),false));
        }
        boolean sendCombat(byte[] bytes) {
            if(adaptive!=null)return adaptive.send(bytes,true);
            return !closed&&state==State.CONNECTED&&channel!=null&&channel.bufferedAmount()<256
                &&channel.send(new DataChannel.Buffer(ByteBuffer.wrap(bytes),false));
        }
        boolean sendWorld(byte[] bytes){
            if(adaptive!=null)return adaptive.send(Arrays.copyOfRange(bytes,4,bytes.length),true);
            return !closed&&state==State.CONNECTED&&channel!=null&&channel.bufferedAmount()<4096&&
                channel.send(new DataChannel.Buffer(ByteBuffer.wrap(bytes),true));
        }
        boolean sendText(byte[] bytes) {
            if(adaptive!=null)return adaptive.send(bytes,true);
            return !closed && state == State.CONNECTED && channel.bufferedAmount() < MAX_PENDING_TEXT_BYTES
                    && channel.send(new DataChannel.Buffer(ByteBuffer.wrap(bytes), false));
        }

        void sendVoiceState() {
            if (!closed && state == State.CONNECTED)
                channel.send(new DataChannel.Buffer(ByteBuffer.wrap(new byte[]{voice ? VOICE_ON : VOICE_OFF}), true));
        }

        void updateVoice() {
            if (closed || audioSender == null) return;
            boolean enabled = voice && remoteVoice && state == State.CONNECTED;
            if (enabled == audioEnabled) return;
            try {
                if (enabled && !audioSender.setTrack(microphone(), false)) {
                    events.voiceError(MultiplayerPeers.this);
                    return;
                }
                pc.setAudioRecording(enabled);
                pc.setAudioPlayout(enabled);
                if (!enabled) audioSender.setTrack(null, false);
                audioEnabled = enabled;
            } catch (RuntimeException | LinkageError failure) {
                // Close the pair if it can no longer reliably start or stop audio.
                events.voiceError(MultiplayerPeers.this);
                fail();
            }
        }

        private synchronized boolean allowText() {
            long now = android.os.SystemClock.elapsedRealtime();
            // Foundation state transport runs at 18 Hz plus health updates;
            // keep the separate communication channel's original chat limit.
            textTokens = Math.min(communication?6:30, textTokens + (now-lastText)/(communication?500.0:40.0));
            lastText = now;
            if (textTokens < 1) return false;
            textTokens--;
            return true;
        }

        void pollStats() {
            if (closed || state != State.CONNECTED || communication || adaptive!=null) return;
            handler.postDelayed(statsTick, 2000);
            if (statsPending || pc == null) return;
            statsPending = true;
            try {
                pc.getStats(report -> handler.post(() -> {
                    statsPending = false;
                    if (closed || state != State.CONNECTED) return;
                    java.util.Map<String,org.webrtc.RTCStats> stats=report.getStatsMap();
                    org.webrtc.RTCStats pair=null;
                    for (org.webrtc.RTCStats s:stats.values()) {
                        if ("transport".equals(s.getType())) {
                            Object selected=s.getMembers().get("selectedCandidatePairId");
                            if(selected instanceof String) pair=stats.get(selected);
                            if(pair!=null) break;
                        }
                    }
                    if(pair==null) for(org.webrtc.RTCStats s:stats.values()) {
                        if("candidate-pair".equals(s.getType()) && Boolean.TRUE.equals(s.getMembers().get("nominated")) && "succeeded".equals(s.getMembers().get("state"))) {pair=s;break;}
                    }
                    if(pair==null) return;
                    Object raw=pair.getMembers().get("currentRoundTripTime");
                    if(!(raw instanceof Number)) return;
                    double ms=((Number)raw).doubleValue()*1000;
                    if(!Double.isFinite(ms)||ms<0||ms>10000) return;
                    smoothPing=smoothPing<0?ms:smoothPing*.65+ms*.35;
                    String route="unknown";
                    org.webrtc.RTCStats local=stats.get(pair.getMembers().get("localCandidateId"));
                    org.webrtc.RTCStats remote=stats.get(pair.getMembers().get("remoteCandidateId"));
                    if(local!=null && remote!=null) {
                        Object l=local.getMembers().get("candidateType"), r=remote.getMembers().get("candidateType");
                        if(l!=null && r!=null) route="relay".equals(l)||"relay".equals(r)?"relay":"direct";
                    }
                    events.networkStats(id,link,(int)Math.round(smoothPing),route);
                }));
            } catch(RuntimeException ignored) { statsPending=false; }
        }

        void diagnostic(String detail){
            if(!closed){events.diagnostic(id,link,detail);android.util.Log.i("DSR-P2P",(communication?"comm":"game")+" · "+detail);}
        }
        void fail(){fail("falha WebRTC");}
        void fail(String reason) {
            if (closed) return;
            diagnostic(reason+" · "+candidateSummary());
            setState(State.FAILED);
            close();
        }

        void dispose(){if(adaptive!=null){adaptive.close();adaptive=null;}close();}
        void close() {
            if (closed) return;
            closed = true;
            handler.removeCallbacks(timeout);
            handler.removeCallbacks(gatherTimeout);
            handler.removeCallbacks(flushIce);
            handler.removeCallbacks(statsTick);
            pendingLocalIce.clear();pendingRemoteIce.clear();
            if (channel != null) {
                channel.unregisterObserver();
                channel.close();
                channel.dispose();
            }
            if (pc != null) pc.dispose();
        }

        @Override public void onStateChange() { handler.post(this::channelState); }
        @Override public void onBufferedAmountChange(long previousAmount) {}
        @Override public void onMessage(DataChannel.Buffer buffer) {
            // The native buffer is only valid during this callback.
            int length = buffer.data.remaining();
            if (buffer.binary) {
                if(!communication&&length>=8&&length<=8200&&buffer.data.get(buffer.data.position()+1)==(byte)0xD7){
                    byte[] frame=new byte[length];buffer.data.get(frame);
                    handler.post(()->{if(!closed&&adaptive!=null)adaptive.receiveDirect(frame);});
                    return;
                }
                if(!communication&&length>4&&length<=8196&&buffer.data.get(buffer.data.position())=='W'&&
                   buffer.data.get(buffer.data.position()+1)=='R'&&buffer.data.get(buffer.data.position()+2)=='S'){
                    if(!allowWorld())return;
                    int version=buffer.data.get(buffer.data.position()+3)&255;
                    if(version!=WorldRegistrySync.VERSION){
                        handler.post(()->{if(!closed&&receivedHello&&state==State.CONNECTED)
                            diagnostic("World Sync incompatível: remoto "+version+" / local "+WorldRegistrySync.VERSION);});
                        return;
                    }
                    try{ByteBuffer body=buffer.data.duplicate();body.position(body.position()+4);
                        String message=StandardCharsets.UTF_8.newDecoder().decode(body).toString();
                        if(message.startsWith("{"))handler.post(()->{if(!closed&&receivedHello&&state==State.CONNECTED)events.message(id,link,message);});
                    }catch(CharacterCodingException ignored){}
                    return;
                }
                if (communication && length == 1) {
                    byte requested = buffer.data.get();
                    if (requested != VOICE_OFF && requested != VOICE_ON) return;
                    requestedVoice = requested == VOICE_ON;
                    if (voiceQueued.compareAndSet(false, true)) handler.post(() -> {
                        voiceQueued.set(false);
                        if (closed || !receivedHello || remoteVoice == requestedVoice) return;
                        remoteVoice = requestedVoice;
                        updateVoice();
                    });
                } else if (length == hello.length && !helloQueued.get()) {
                    byte[] received = new byte[length];
                    buffer.data.get(received);
                    if (Arrays.equals(hello, received) && helloQueued.compareAndSet(false, true)) handler.post(() -> {
                        if (!closed && !receivedHello) {
                            receivedHello = true;
                            checkHello();
                        }
                    });
                }
                return;
            }
            if (!communication) {
                if(length==0 || length>8192 || !allowText()) return;
                try {
                    String message=StandardCharsets.UTF_8.newDecoder().decode(buffer.data).toString();
                    if(!message.startsWith("{")) return;
                    handler.post(()->{if(!closed && receivedHello && state==State.CONNECTED) events.message(id,link,message);});
                } catch(CharacterCodingException ignored) {}
                return;
            }
            if (length == 0 || length > 4 * MultiplayerCommunication.MAX_TEXT || !allowText()) return;
            try {
                String message = StandardCharsets.UTF_8.newDecoder().decode(buffer.data).toString();
                if (!MultiplayerCommunication.validText(message)) return;
                handler.post(() -> {
                    if (!closed && receivedHello) events.message(id, link, message);
                });
            } catch (CharacterCodingException invalid) {
                // Ignore malformed UTF-8 from the other peer.
            }
        }
        @Override public void onDataChannel(DataChannel value) { handler.post(() -> bind(value)); }
        @Override public void onIceGatheringChange(PeerConnection.IceGatheringState state) {
            if (state == PeerConnection.IceGatheringState.COMPLETE) handler.post(() -> {
                if(closed)return;
                sendLocalDescription();
                if(trickle)flushLocalIce();
                diagnostic("coleta ICE concluída · "+candidateSummary());
            });
        }
        @Override public void onIceConnectionChange(PeerConnection.IceConnectionState ice) {
            handler.post(() -> {
                if (closed) return;
                diagnostic("ICE: "+ice);
                switch (ice) {
                    case CONNECTED:
                    case COMPLETED: checkHello(); break;
                    case DISCONNECTED:
                        if (state == State.CONNECTED) {
                            setState(State.INTERRUPTED);
                            handler.postDelayed(timeout, INTERRUPTED_MS);
                        }
                        break;
                    case FAILED:
                    case CLOSED: fail("ICE "+ice); break;
                    default: break;
                }
            });
        }
        @Override public void onSignalingChange(PeerConnection.SignalingState state) {}
        @Override public void onIceConnectionReceivingChange(boolean receiving) {}
        @Override public void onIceCandidate(IceCandidate candidate) {
            handler.post(()->{
                if(closed)return;
                if(candidate.sdp.contains(" typ host"))hostCandidates++;
                else if(candidate.sdp.contains(" typ srflx"))srflxCandidates++;
                else if(candidate.sdp.contains(" typ relay"))relayCandidates++;
                if(!trickle||trickled>=80||pendingLocalIce.size()>=80)return;
                pendingLocalIce.add(candidate);
                if(localSent&&!handler.hasCallbacks(flushIce))handler.postDelayed(flushIce,400);
            });
        }
        @Override public void onIceCandidatesRemoved(IceCandidate[] candidates) {}
        @Override public void onAddStream(MediaStream stream) {}
        @Override public void onRemoveStream(MediaStream stream) {}
        @Override public void onRenegotiationNeeded() {}
    }
}
