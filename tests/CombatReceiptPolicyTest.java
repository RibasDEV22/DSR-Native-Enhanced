package com.dsrnative.app;
public final class CombatReceiptPolicyTest {
    private static void check(boolean ok){if(!ok)throw new AssertionError();}
    public static void main(String[] args){
        check(CombatReceiptPolicy.acknowledge(0,8,8));
        check(CombatReceiptPolicy.acknowledge(4,8,5));
        check(!CombatReceiptPolicy.acknowledge(4,8,4));
        check(!CombatReceiptPolicy.acknowledge(4,8,9));
        check(!CombatReceiptPolicy.acknowledge(4,8,0));
        check(CombatReceiptPolicy.newReceipt(4,5));
        check(!CombatReceiptPolicy.newReceipt(4,4));
        check(!CombatReceiptPolicy.newReceipt(4,3));
        check(CombatReceiptPolicy.valid(100,80,3000));
        check(!CombatReceiptPolicy.valid(100,100,0));
        check(!CombatReceiptPolicy.valid(100,-1,0));
        check(!CombatReceiptPolicy.valid(100,80,3001));
    }
}
