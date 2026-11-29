package com.dsrnative.app;

import android.content.Context;
import android.os.Handler;
import android.os.HandlerThread;
import org.webrtc.DataChannel;
import org.webrtc.IceCandidate;
import org.webrtc.MediaConstraints;
import org.webrtc.MediaStream;
import org.webrtc.PeerConnection;
import org.webrtc.PeerConnectionFactory;
import org.webrtc.SdpObserver;
import org.webrtc.SessionDescription;

import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** WebRTC data channels, with all native calls serialized off the UI/game threads. */
final class MultiplayerPeers {
    interface Events {
        void signal(String id, String link, String kind, String sdp);
        void state(String id, String link, State state);
    }

    enum State { CONNECTING, CONNECTED, INTERRUPTED, FAILED }

    private static final String CHANNEL = "dsr-foundation-v1";
    private static final byte[] HELLO = CHANNEL.getBytes(StandardCharsets.US_ASCII);
    private static final long GATHER_MS = 10000, CONNECT_MS = 40000, INTERRUPTED_MS = 12000;

    private final Context context;
    private final Events events;
    private final Map<String, Peer> peers = new HashMap<>();
    private HandlerThread thread;
    private Handler worker;
    private PeerConnectionFactory factory;
    private static boolean initialized;

    MultiplayerPeers(Context context, Events events) {
        this.context = context.getApplicationContext();
        this.events = events;
    }

    void open(String id, String link, boolean host, List<PeerConnection.IceServer> ice) {
        if (worker == null) {
            thread = new HandlerThread("DSR-P2P", android.os.Process.THREAD_PRIORITY_BACKGROUND);
            thread.start();
            worker = new Handler(thread.getLooper());
        }
        worker.post(() -> {
            remove(id);
            Peer peer = new Peer(worker, id, link, host);
            peers.put(id, peer);
            try {
                if (factory == null) {
                    synchronized (MultiplayerPeers.class) {
                        if (!initialized) {
                            PeerConnectionFactory.initialize(PeerConnectionFactory.InitializationOptions
                                    .builder(context).createInitializationOptions());
                            initialized = true;
                        }
                    }
                    factory = PeerConnectionFactory.builder().createPeerConnectionFactory();
                }
                peer.open(ice);
            } catch (RuntimeException | LinkageError failure) {
                android.util.Log.w("DSRNative", "Unable to start Multiplayer WebRTC", failure);
                peer.fail();
            }
        });
    }

    void signal(String id, String link, String kind, String sdp) {
        if (worker == null) return;
        worker.post(() -> {
            Peer peer = peers.get(id);
            if (peer != null && link.equals(peer.link) && !peer.closed) peer.signal(kind, sdp);
        });
    }

    void close(String id) {
        if (worker != null) worker.post(() -> remove(id));
    }

    private void remove(String id) {
        Peer peer = peers.remove(id);
        if (peer != null) peer.close();
    }

    void shutdown() {
        if (worker == null) return;
        HandlerThread owner = thread;
        worker.post(() -> {
            for (Peer peer : peers.values()) peer.close();
            peers.clear();
            if (factory != null) factory.dispose();
            factory = null;
            owner.quitSafely();
        });
    }

    private final class Peer implements PeerConnection.Observer, DataChannel.Observer {
        final Handler handler;
        final String id, link;
        final boolean host;
        final Runnable gatherTimeout = this::sendLocalDescription;
        final Runnable timeout = this::fail;
        PeerConnection pc;
        DataChannel channel;
        State state = State.CONNECTING;
        boolean localDescriptionSet, localSent, remoteSet, sentHello, receivedHello, closed;

        Peer(Handler handler, String id, String link, boolean host) {
            this.handler = handler;
            this.id = id;
            this.link = link;
            this.host = host;
        }

        void open(List<PeerConnection.IceServer> ice) {
            PeerConnection.RTCConfiguration config = new PeerConnection.RTCConfiguration(ice);
            config.sdpSemantics = PeerConnection.SdpSemantics.UNIFIED_PLAN;
            pc = factory.createPeerConnection(config, this);
            if (pc == null) { fail(); return; }
            handler.postDelayed(timeout, CONNECT_MS);
            if (host) {
                bind(pc.createDataChannel(CHANNEL, new DataChannel.Init()));
                if (!closed) pc.createOffer(new Sdp(true, null), new MediaConstraints());
            }
        }

        void signal(String kind, String sdp) {
            if (pc == null || remoteSet || !(host ? "answer" : "offer").equals(kind)) return;
            remoteSet = true;
            SessionDescription.Type type = host ? SessionDescription.Type.ANSWER : SessionDescription.Type.OFFER;
            pc.setRemoteDescription(new Sdp(false, () -> {
                if (!host) pc.createAnswer(new Sdp(true, null), new MediaConstraints());
            }), new SessionDescription(type, sdp));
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
                        if (pc.iceGatheringState() == PeerConnection.IceGatheringState.COMPLETE)
                            sendLocalDescription();
                        else handler.postDelayed(gatherTimeout, GATHER_MS);
                    }), sdp);
                });
            }
            @Override public void onSetSuccess() {
                handler.post(() -> { if (!closed && completion != null) completion.run(); });
            }
            @Override public void onCreateFailure(String error) { handler.post(Peer.this::fail); }
            @Override public void onSetFailure(String error) { handler.post(Peer.this::fail); }
        }

        void sendLocalDescription() {
            if (closed || !localDescriptionSet || localSent) return;
            SessionDescription description = pc.getLocalDescription();
            if (description == null) { fail(); return; }
            handler.removeCallbacks(gatherTimeout);
            localSent = true;
            events.signal(id, link, host ? "offer" : "answer", description.description);
        }

        void bind(DataChannel value) {
            if (value == null) { fail(); return; }
            if (closed || channel != null || !CHANNEL.equals(value.label())) {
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
                    if (!sentHello) sentHello = channel.send(new DataChannel.Buffer(ByteBuffer.wrap(HELLO), true));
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
                setState(State.CONNECTED);
            }
        }

        void setState(State next) {
            if (state == next) return;
            state = next;
            events.state(id, link, state);
        }

        void fail() {
            if (closed) return;
            setState(State.FAILED);
            close();
        }

        void close() {
            if (closed) return;
            closed = true;
            handler.removeCallbacks(timeout);
            handler.removeCallbacks(gatherTimeout);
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
            if (!buffer.binary || buffer.data.remaining() != HELLO.length) return;
            for (byte expected : HELLO) if (buffer.data.get() != expected) return;
            handler.post(() -> {
                if (!closed && !receivedHello) {
                    receivedHello = true;
                    checkHello();
                }
            });
        }
        @Override public void onDataChannel(DataChannel value) { handler.post(() -> bind(value)); }
        @Override public void onIceGatheringChange(PeerConnection.IceGatheringState state) {
            if (state == PeerConnection.IceGatheringState.COMPLETE) handler.post(this::sendLocalDescription);
        }
        @Override public void onIceConnectionChange(PeerConnection.IceConnectionState ice) {
            handler.post(() -> {
                if (closed) return;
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
                    case CLOSED: fail(); break;
                    default: break;
                }
            });
        }
        @Override public void onSignalingChange(PeerConnection.SignalingState state) {}
        @Override public void onIceConnectionReceivingChange(boolean receiving) {}
        @Override public void onIceCandidate(IceCandidate candidate) {}
        @Override public void onIceCandidatesRemoved(IceCandidate[] candidates) {}
        @Override public void onAddStream(MediaStream stream) {}
        @Override public void onRemoveStream(MediaStream stream) {}
        @Override public void onRenegotiationNeeded() {}
    }
}
