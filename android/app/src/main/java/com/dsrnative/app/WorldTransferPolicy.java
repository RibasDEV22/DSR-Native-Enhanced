package com.dsrnative.app;

import java.util.Arrays;

/** Pure, monotonic-time rules for the world snapshot transport. */
final class WorldTransferPolicy {
    static final long FRESH_MS=500, TTL_MS=5000, HEARTBEAT_MS=1800, REINSTALL_MS=1000;
    private WorldTransferPolicy(){}
    static boolean fresh(long now,long at,long limit){return now>=at&&now-at<limit;}
    static boolean ready(int[] local,long localAt,int[] remote,long remoteAt,long now){
        return local!=null&&local.length>=2&&remote!=null&&remote.length>=2&&
            local[0]==remote[0]&&fresh(now,localAt,FRESH_MS)&&fresh(now,remoteAt,TTL_MS);
    }
    static boolean start(int[] current,int[] delivered,long deliveredAt,long now){
        return current!=null&&(delivered==null||!Arrays.equals(current,delivered)||
            !fresh(now,deliveredAt,HEARTBEAT_MS));
    }
    // A receipt can arrive before the worker's final send callback or
    // during a retransmission. All fragments must at least have been
    // submitted for the same revision.
    static boolean receipt(long rev,int map,long expectedRev,int expectedMap,boolean finalSubmitted){
        return rev>0&&map>0&&rev==expectedRev&&map==expectedMap&&finalSubmitted;
    }
}
