package com.dsrnative.app;
public final class WorldTransferPolicyTest {
    private static void check(boolean ok){if(!ok)throw new AssertionError();}
    public static void main(String[] args){
        int[] host={167837696,1,42},same=host.clone(),other={167837696,1,43},differentMap={167903232,1,42};
        check(WorldTransferPolicy.ready(same,1000,host,900,1100));
        check(!WorldTransferPolicy.ready(differentMap,1000,host,900,1100));
        check(!WorldTransferPolicy.ready(same,600,host,900,1100));
        check(!WorldTransferPolicy.ready(same,5800,host,900,5900));
        check(!WorldTransferPolicy.ready(same,1200,host,900,1100));
        check(WorldTransferPolicy.start(host,null,0,1000));
        check(!WorldTransferPolicy.start(host,same,1000,1100));
        check(WorldTransferPolicy.start(other,same,1000,1100));
        check(WorldTransferPolicy.start(host,same,1000,2800));
        check(WorldTransferPolicy.receipt(7,host[0],7,host[0],true));
        check(!WorldTransferPolicy.receipt(7,host[0],7,host[0],false));
        check(!WorldTransferPolicy.receipt(6,host[0],7,host[0],true));
        check(!WorldTransferPolicy.receipt(7,differentMap[0],7,host[0],true));
    }
}
